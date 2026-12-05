#![cfg_attr(target_os = "none", no_std)]

use chaos_sdk::{
    ApiTable, DirectoryEntry, Host, ModuleDescriptor, DIRECTORY_PAGE_SIZE, ENTRY_DIRECTORY,
    MAX_TEXT,
};
use core::{ffi::c_void, str};

mod page;

#[cfg_attr(target_os = "none", no_mangle)]
#[cfg_attr(target_os = "none", link_section = ".rodata.chaos_module_descriptor")]
pub static CHAOS_MODULE_DESCRIPTOR: ModuleDescriptor =
    ModuleDescriptor::new("file_management", activate, deactivate);

unsafe extern "C" fn activate(api: *const ApiTable, context: *mut c_void) -> i32 {
    let result = unsafe { Host::from_raw(api, context) }.and_then(|host| {
        let Ok(reader) = host.page_directory_reader() else {
            return publish_preview(&host);
        };
        host.register_page(page::PAGE_TITLE, page::render, page::close)?;
        unsafe { page::activate(reader) };
        if publish_preview(&host).is_err() {
            host.publish_text("目录暂时无法读取")?;
        }
        Ok(())
    });
    result.err().unwrap_or(0)
}

fn publish_preview(host: &Host<'_>) -> Result<(), i32> {
    let mut entries = [DirectoryEntry::EMPTY; DIRECTORY_PAGE_SIZE];
    let count = host.read_data_directory(0, &mut entries)?;
    let mut preview = [0u8; MAX_TEXT];
    let root = b"/data";
    preview[..root.len()].copy_from_slice(root);
    let mut length = root.len();
    for entry in &entries[..count] {
        let name = entry
            .name_bytes()
            .and_then(|name| str::from_utf8(name).ok())
            .filter(|name| !name.bytes().any(|byte| byte.is_ascii_control()))
            .unwrap_or("(unreadable name)");
        let suffix = if entry.kind == ENTRY_DIRECTORY {
            b"/".as_slice()
        } else {
            b""
        };
        let end = length + 1 + name.len() + suffix.len();
        if end + b"\n...".len() > preview.len() {
            preview[length..length + 4].copy_from_slice(b"\n...");
            length += 4;
            break;
        }
        preview[length] = b'\n';
        preview[length + 1..end - suffix.len()].copy_from_slice(name.as_bytes());
        preview[end - suffix.len()..end].copy_from_slice(suffix);
        length = end;
    }
    let text = str::from_utf8(&preview[..length]).map_err(|_| chaos_sdk::INVALID)?;
    host.publish_text(text)
}

unsafe extern "C" fn deactivate() -> i32 {
    unsafe { page::deactivate() };
    0
}

#[cfg(all(target_os = "none", not(test)))]
#[panic_handler]
fn panic(_: &core::panic::PanicInfo<'_>) -> ! {
    loop {
        core::hint::spin_loop()
    }
}
