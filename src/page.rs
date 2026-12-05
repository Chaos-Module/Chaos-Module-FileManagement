use core::{ffi::c_void, ptr, str};

use chaos_sdk::{
    DirectoryEntry, PageDirectoryReader, DIRECTORY_PAGE_SIZE, ENTRY_DIRECTORY, ENTRY_FILE, INVALID,
    NO_SPACE, UNAVAILABLE,
};
use chaos_ui::{self as ui, ButtonKind, ButtonSpec, LabelSpec, PluginUi, THEME};

const PAGE_SIZE: u32 = DIRECTORY_PAGE_SIZE as u32;
pub(crate) const PAGE_TITLE: &str = "文件管理";
const EMPTY: &[u8] = b"\0";

// Core invokes these hooks serially on the UI owner. The drawing pointer and
// label handles are valid only between render and close.
static mut READER: Option<PageDirectoryReader> = None;
static mut VIEW: Option<View> = None;

#[derive(Clone, Copy)]
struct View {
    drawing: *const PluginUi,
    status: *mut c_void,
    rows: [*mut c_void; DIRECTORY_PAGE_SIZE],
    offset: u32,
    has_next: bool,
}

pub(crate) unsafe fn activate(reader: PageDirectoryReader) {
    unsafe { READER = Some(reader) };
}

pub(crate) unsafe fn deactivate() {
    unsafe {
        close();
        READER = None;
    }
}

pub(crate) unsafe extern "C" fn close() {
    unsafe { VIEW = None };
}

pub(crate) unsafe extern "C" fn render(raw: *const c_void, root: *mut c_void) -> i32 {
    let Some(drawing) = (unsafe { PluginUi::from_raw(raw) }) else {
        return INVALID;
    };
    if root.is_null() || unsafe { READER }.is_none() {
        return UNAVAILABLE;
    }

    let backend = &drawing.backend;
    unsafe {
        ui::titled_header(
            backend,
            &drawing.overlay,
            root,
            "文件管理\0".as_bytes(),
            drawing.back,
        );
    }
    let content = unsafe { ui::page_content(backend, root) };
    if content.is_null() {
        return NO_SPACE;
    }
    unsafe { (drawing.configure_content)(content) };

    let status = unsafe {
        ui::label(
            backend,
            content,
            LabelSpec {
                text: b"/data\0",
                x: 20,
                y: 11,
                size: 24,
                ..LabelSpec::default()
            },
        )
    };
    let controls = [
        (
            6,
            "上一页\0".as_bytes(),
            previous as unsafe extern "C" fn(*mut c_void),
        ),
        (117, "刷新\0".as_bytes(), refresh),
        (228, "下一页\0".as_bytes(), next),
    ];
    for (x, text, on_click) in controls {
        let button = unsafe {
            ui::button(
                backend,
                content,
                ButtonSpec {
                    x,
                    y: 51,
                    w: 102,
                    h: 52,
                    kind: ButtonKind::Secondary,
                    text,
                },
                on_click,
            )
        };
        if button.obj.is_null() || button.label.is_null() {
            return NO_SPACE;
        }
    }

    let mut rows = [ptr::null_mut(); DIRECTORY_PAGE_SIZE];
    for (index, row) in rows.iter_mut().enumerate() {
        *row = unsafe {
            ui::label(
                backend,
                content,
                LabelSpec {
                    text: EMPTY,
                    x: 20,
                    y: 117 + 43 * index as i32,
                    size: 24,
                    ..LabelSpec::default()
                },
            )
        };
    }
    if status.is_null() || rows.iter().any(|row| row.is_null()) {
        return NO_SPACE;
    }
    unsafe { ui::list_spacer(backend, content, 117 + 43 * DIRECTORY_PAGE_SIZE as i32, 14) };
    let mut view = View {
        drawing,
        status,
        rows,
        offset: 0,
        has_next: false,
    };
    unsafe {
        update(&mut view, 0);
        VIEW = Some(view);
    }
    0
}

unsafe extern "C" fn previous(_: *mut c_void) {
    unsafe { dispatch(|view| view.offset.checked_sub(PAGE_SIZE)) };
}

unsafe extern "C" fn refresh(_: *mut c_void) {
    unsafe { dispatch(|_| Some(0)) };
}

unsafe extern "C" fn next(_: *mut c_void) {
    unsafe {
        dispatch(|view| {
            if view.has_next {
                view.offset.checked_add(PAGE_SIZE)
            } else {
                None
            }
        })
    };
}

unsafe fn dispatch(select: impl FnOnce(View) -> Option<u32>) {
    let Some(mut view) = (unsafe { VIEW }) else {
        return;
    };
    if let Some(offset) = select(view) {
        unsafe {
            update(&mut view, offset);
            VIEW = Some(view);
        }
    }
}

unsafe fn update(view: &mut View, offset: u32) {
    let Some(reader) = (unsafe { READER }) else {
        return;
    };
    let backend = unsafe { &(*view.drawing).backend };
    let mut entries = [DirectoryEntry::EMPTY; DIRECTORY_PAGE_SIZE];
    let loaded = unsafe { read_page(reader, offset, &mut entries) };
    let (count, has_next) = match loaded {
        Ok((0, _)) if offset != 0 => {
            view.has_next = false;
            unsafe {
                ui::label_set_text(backend, view.status, "目录已变更，请刷新\0".as_bytes())
            };
            return;
        }
        Ok(page) => page,
        Err(_) => {
            unsafe {
                ui::label_set_text(backend, view.status, "读取失败，请刷新\0".as_bytes())
            };
            return;
        }
    };
    view.offset = offset;
    view.has_next = has_next;
    let mut path = [0; 24];
    let status = if count == 0 {
        "/data · 空目录\0".as_bytes()
    } else {
        page_status(&mut path, offset / PAGE_SIZE + 1)
    };
    unsafe { ui::label_set_text(backend, view.status, status) };
    for (index, label) in view.rows.iter().copied().enumerate() {
        let mut bytes = [0u8; 64];
        let text = if index < count {
            entry_label(&mut bytes, &entries[index])
        } else {
            EMPTY
        };
        unsafe {
            ui::label_set_text(backend, label, text);
            ui::label_set_color(
                backend,
                label,
                if index < count && entries[index].kind == ENTRY_DIRECTORY {
                    THEME.accent
                } else {
                    THEME.text
                },
            );
        }
    }
}

unsafe fn read_page(
    reader: PageDirectoryReader,
    offset: u32,
    entries: &mut [DirectoryEntry; DIRECTORY_PAGE_SIZE],
) -> Result<(usize, bool), i32> {
    page_with_lookahead(offset, entries, |start, rows| unsafe {
        reader.read_data_directory(start, rows)
    })
}

fn page_with_lookahead(
    offset: u32,
    entries: &mut [DirectoryEntry; DIRECTORY_PAGE_SIZE],
    mut read: impl FnMut(u32, &mut [DirectoryEntry]) -> Result<usize, i32>,
) -> Result<(usize, bool), i32> {
    let count = read(offset, entries)?;
    let has_next = if count == DIRECTORY_PAGE_SIZE {
        match offset.checked_add(PAGE_SIZE) {
            Some(next_offset) => read(next_offset, &mut [DirectoryEntry::EMPTY])? != 0,
            None => false,
        }
    } else {
        false
    };
    Ok((count, has_next))
}

fn page_status(out: &mut [u8; 24], mut page: u32) -> &[u8] {
    let prefix = b"/data  ";
    out[..prefix.len()].copy_from_slice(prefix);
    let mut digits = [0; 10];
    let mut start = digits.len();
    loop {
        start -= 1;
        digits[start] = b'0' + (page % 10) as u8;
        page /= 10;
        if page == 0 {
            break;
        }
    }
    let end = prefix.len() + digits.len() - start;
    out[prefix.len()..end].copy_from_slice(&digits[start..]);
    out[end] = 0;
    &out[..=end]
}

fn entry_label<'a>(out: &'a mut [u8; 64], entry: &DirectoryEntry) -> &'a [u8] {
    let prefix = match entry.kind {
        ENTRY_DIRECTORY => "目录  ",
        ENTRY_FILE => "文件  ",
        _ => "其他  ",
    };
    let name = entry
        .name_bytes()
        .and_then(|name| str::from_utf8(name).ok())
        .filter(|name| !name.chars().any(char::is_control))
        .unwrap_or("无法显示名称");
    out[..prefix.len()].copy_from_slice(prefix.as_bytes());
    let mut end = prefix.len();
    let mut columns = 0;
    for character in name.chars() {
        columns += if character.is_ascii() { 1 } else { 2 };
        if columns > 16 {
            out[end..end + 3].copy_from_slice("…".as_bytes());
            end += 3;
            break;
        }
        end += character.encode_utf8(&mut out[end..]).len();
    }
    out[end] = 0;
    &out[..=end]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn exact_full_page_and_end_of_directory() {
        let mut rows = [DirectoryEntry::EMPTY; DIRECTORY_PAGE_SIZE];
        let read = |offset: u32, out: &mut [DirectoryEntry]| {
            Ok(out.len().min(16u32.saturating_sub(offset) as usize))
        };
        assert_eq!(page_with_lookahead(0, &mut rows, read), Ok((8, true)));
        assert_eq!(page_with_lookahead(8, &mut rows, read), Ok((8, false)));
        assert_eq!(page_with_lookahead(16, &mut rows, read), Ok((0, false)));
        assert_eq!(page_with_lookahead(14, &mut rows, read), Ok((2, false)));
    }

    #[test]
    fn page_marker_and_entry_names_are_terminated() {
        let mut status = [0; 24];
        assert_eq!(page_status(&mut status, 42), b"/data  42\0");
        let mut entry = DirectoryEntry::EMPTY;
        entry.kind = ENTRY_DIRECTORY;
        let name = "一二三四五六七八九".as_bytes();
        entry.name[..name.len()].copy_from_slice(name);
        let mut label = [0; 64];
        assert_eq!(
            entry_label(&mut label, &entry),
            "目录  一二三四五六七八…\0".as_bytes()
        );
        entry.name[0] = 0xff;
        assert_eq!(
            entry_label(&mut label, &entry),
            "目录  无法显示名称\0".as_bytes()
        );
    }
}
