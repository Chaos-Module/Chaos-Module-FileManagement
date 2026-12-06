/* SPDX-License-Identifier: Apache-2.0 */
#include "cube_plugin.h"

enum {
    DIRECTORY_PAGE,
    FILE_PAGE,
    PREVIEW_PAGE,
    DELETE_PAGE,
    CREATE_PAGE,
    ROWS = CUBE_DIRECTORY_PAGE_ROWS - 1,
    REFRESH = 1,
    PARENT,
    ROOT,
    PREVIOUS,
    NEXT,
    VIEW_CONTENTS,
    VIEW_HEX,
    DELETE_ENTRY,
    CONFIRM_DELETE,
    CREATE_DIRECTORY,
    EDIT_NAME,
    FIRST_ENTRY = 16,
    NAME_KEY_BASE = 256,
};

typedef struct {
    uint8_t bytes[CUBE_DATA_RELATIVE_PATH_BYTES];
    uint32_t length;
    uint32_t offset;
} Location;

enum OperationPhase { IDLE, REVIEW, SUBMIT, WAIT, DONE };

static struct {
    uint8_t path[CUBE_DATA_RELATIVE_PATH_BYTES];
    uint32_t length, kind;
    enum OperationPhase phase;
    int32_t result;
} removal;

static struct {
    uint8_t draft[CUBE_DIRECTORY_NAME_BYTES];
    uint32_t length, layout, letters;
    enum OperationPhase phase;
    int32_t result;
} creation;

static const cube_host_v1 *host;
static Location current, requested;
static cube_directory_entry_v1 entries[CUBE_DIRECTORY_PAGE_ROWS];
static uint8_t selected_path[CUBE_DATA_RELATIVE_PATH_BYTES + 1 + CUBE_DIRECTORY_NAME_BYTES];
static uint32_t count, selected_length, selected_name;
static int pending, has_next, preview_hex;

static void copy(uint8_t *out, const uint8_t *src, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i)
        out[i] = src[i];
}

static uint32_t name_length(const uint8_t *name) {
    uint32_t n = 0;
    while (n < CUBE_DIRECTORY_NAME_BYTES && name[n])
        ++n;
    return n;
}

static void queue_current(uint32_t offset) {
    copy(requested.bytes, current.bytes, current.length);
    requested.length = current.length;
    requested.offset = offset;
}

static void reset(void) {
    current.length = current.offset = count = selected_length = 0;
    preview_hex = 0;
    has_next = 0;
    removal.phase = IDLE;
    creation.phase = IDLE;
    queue_current(0);
    pending = 1;
}

static int32_t activate(const cube_host_v1 *api) {
    if (!api || api->size < sizeof(*api) || api->abi != CUBE_ABI_V1)
        return -1;
    host = api;
    reset();
    return 0;
}

static int32_t deactivate(void) {
    host = NULL;
    reset();
    return 0;
}

static const char *title(uint32_t page) {
    if (page == CREATE_PAGE)
        return "新建目录";
    if (page == DELETE_PAGE)
        return removal.kind == CUBE_DIRECTORY_FOLDER ? "删除目录" : "删除文件";
    if (page == PREVIEW_PAGE)
        return "文件预览";
    return page == FILE_PAGE ? "文件信息" : "文件管理";
}

/* Returns 0 for invalid UTF-8 and -1 for an incomplete final character. */
static int utf8_sequence(const uint8_t *bytes, uint32_t length) {
    uint8_t first = bytes[0];
    if (first < 0x80)
        return 1;
    uint32_t rest = first >= 0xc2 && first <= 0xdf ? 1
                  : first >= 0xe0 && first <= 0xef ? 2
                  : first >= 0xf0 && first <= 0xf4 ? 3 : 0;
    if (!rest)
        return 0;
    if (length > 1) {
        uint8_t second = bytes[1];
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0)
            || (first == 0xf0 && second < 0x90) || (first == 0xf4 && second > 0x8f))
            return 0;
    }
    for (uint32_t i = 1; i <= rest && i < length; ++i)
        if ((bytes[i] & 0xc0) != 0x80)
            return 0;
    return length <= rest ? -1 : (int)rest + 1;
}

static const char *display_name(const uint8_t *name, uint32_t length) {
    for (uint32_t i = 0; i < length;) {
        int width = utf8_sequence(name + i, length - i);
        if (name[i] < 0x20 || name[i] == 0x7f || width <= 0)
            return "无法显示名称";
        i += (uint32_t)width;
    }
    return (const char *)name;
}

static const char *path_label(uint8_t *out, const uint8_t *relative, uint32_t length) {
    uint32_t n = 5;
    copy(out, (const uint8_t *)"/data", n);
    if (length) {
        out[n++] = '/';
        copy(out + n, relative, length);
        n += length;
    }
    out[n] = 0;
    return display_name(out, n);
}

static int same_path(const uint8_t *left, const uint8_t *right, uint32_t length) {
    for (uint32_t i = 0; i < length; ++i) {
        if (left[i] != right[i])
            return 0;
    }
    return 1;
}

static int writing(void) {
    return removal.phase == WAIT || creation.phase == WAIT;
}

static uint32_t name_capacity(void) {
    const uint32_t prefix = current.length + (current.length != 0);
    if (prefix >= CUBE_DATA_RELATIVE_PATH_BYTES)
        return 0;
    const uint32_t room = CUBE_DATA_RELATIVE_PATH_BYTES - prefix;
    return room < sizeof(creation.draft) ? room : sizeof(creation.draft) - 1;
}

static int usable_name(void) {
    return creation.length != 0 &&
        !(creation.draft[0] == '.' &&
          (creation.length == 1 || (creation.length == 2 && creation.draft[1] == '.')));
}

static int32_t edit_name(uint32_t action) {
    if (creation.phase == DONE && creation.result != 0 && action == EDIT_NAME) {
        creation.phase = REVIEW;
    } else if (creation.phase == REVIEW && action >= NAME_KEY_BASE) {
        uint32_t key = action - NAME_KEY_BASE;
        switch (key) {
        case CUBE_KEY_SUBMIT:
            if (!usable_name())
                return -1;
            creation.phase = SUBMIT;
            break;
        case CUBE_KEY_SHIFT:
            creation.letters = creation.letters == CUBE_KEYS_LOWER ? CUBE_KEYS_UPPER : CUBE_KEYS_LOWER;
            creation.layout = creation.letters;
            break;
        case CUBE_KEY_MODE:
            creation.layout = creation.layout == CUBE_KEYS_SYMBOLS ? creation.letters : CUBE_KEYS_SYMBOLS;
            break;
        case CUBE_KEY_BACKSPACE:
            if (creation.length)
                --creation.length;
            break;
        case CUBE_KEY_CLEAR:
            creation.length = 0;
            break;
        default:
            if (key < ' ' || key > '~' || key == '/' || creation.length >= name_capacity())
                return -1;
            creation.draft[creation.length++] = (uint8_t)key;
            break;
        }
        creation.draft[creation.length] = 0;
    } else {
        return -1;
    }
    host->redraw(host->owner);
    return 0;
}

static void update_create(uint32_t page, const cube_create_directory_ui_v1 *api) {
    const uint32_t owner = api->actions.files.directory.ui.owner;
    if (creation.phase == SUBMIT) {
        if (page != CREATE_PAGE) {
            creation.phase = IDLE;
            return;
        }
        uint8_t path[CUBE_DATA_RELATIVE_PATH_BYTES];
        uint32_t length = current.length;
        copy(path, current.bytes, length);
        if (length)
            path[length++] = '/';
        copy(path + length, creation.draft, creation.length);
        creation.result = api->create_directory(owner, path, length + creation.length);
        creation.phase = creation.result == 0 ? WAIT : DONE;
    } else if (creation.phase == WAIT) {
        int32_t result = api->actions.remove_result(owner);
        if (result == 1)
            return;
        creation.result = result;
        creation.phase = DONE;
        if (result == 0 && !pending) {
            queue_current(0);
            pending = 1;
        }
    }
}

static int32_t render_creation(const cube_ui_v1 *ui, const cube_name_input_ui_v1 *api) {
    enum { VISIBLE_TAIL = 13 };
    uint8_t tail[VISIBLE_TAIL + 4];
    const char *name = creation.length ? (const char *)creation.draft : " ";
    if (creation.phase == REVIEW && creation.length > VISIBLE_TAIL) {
        copy(tail, (const uint8_t *)"...", 3);
        copy(tail + 3, creation.draft + creation.length - VISIBLE_TAIL, VISIBLE_TAIL + 1);
        name = (const char *)tail;
    }
    ui->row(ui->parent, "目录名称", name, 0, CUBE_ROW_INFO);
    if (creation.phase == REVIEW)
        return api->keyboard(ui->owner, ui->parent, creation.layout, NAME_KEY_BASE, usable_name());
    if (creation.phase == WAIT)
        ui->row(ui->parent, "正在创建", NULL, 0, CUBE_ROW_INFO);
    else if (creation.phase == DONE) {
        const char *result = "创建失败";
        if (creation.result == 0)
            result = "目录已创建";
        else if (creation.result == -17)
            result = "同名条目已存在";
        else if (creation.result == -13)
            result = "此处不可创建目录";
        ui->row(ui->parent, result, NULL, 0, CUBE_ROW_INFO);
        if (creation.result != 0)
            ui->row(ui->parent, "修改名称", NULL, EDIT_NAME, 0);
    }
    return 0;
}

static void move_to_parent(Location *location) {
    while (location->length) {
        if (location->bytes[--location->length] == '/')
            break;
    }
}

static void finish_remove(int32_t result) {
    removal.result = result;
    removal.phase = DONE;
    if (result != 0)
        return;
    queue_current(0);
    if (removal.kind == CUBE_DIRECTORY_FOLDER && current.length == removal.length &&
        same_path(current.bytes, removal.path, removal.length))
        move_to_parent(&requested);
    if (selected_length == removal.length && same_path(selected_path, removal.path, removal.length))
        selected_length = 0;
    pending = 1;
}

static void update_remove(uint32_t page, const cube_file_actions_ui_v1 *api) {
    const uint32_t owner = api->files.directory.ui.owner;
    if (removal.phase == SUBMIT) {
        if (page != DELETE_PAGE) {
            removal.phase = IDLE;
            return;
        }
        int32_t submitted = api->remove_entry(owner, removal.path, removal.length, removal.kind);
        if (submitted != 0) {
            finish_remove(submitted);
            return;
        }
        removal.phase = WAIT;
    }
    if (removal.phase == WAIT) {
        int32_t result = api->remove_result(owner);
        if (result != 1)
            finish_remove(result);
    }
}

static const char *remove_status(int32_t result) {
    switch (result) {
    case 0: return "已删除";
    case -2: return "条目已不存在";
    case -13: return "此条目不可删除";
    case -16: return "有其他文件操作正在处理";
    case -39: return "目录非空，无法删除";
    case -116: return "条目已变更，请刷新";
    default: return "删除失败";
    }
}

static void render_removal(const cube_ui_v1 *ui) {
    uint8_t path[CUBE_DATA_RELATIVE_PATH_BYTES + 7];
    ui->row(ui->parent, "路径", path_label(path, removal.path, removal.length), 0, CUBE_ROW_INFO);
    if (removal.phase == REVIEW) {
        if (removal.kind == CUBE_DIRECTORY_FOLDER)
            ui->row(ui->parent, "仅可删除空目录", NULL, 0, CUBE_ROW_TEXT);
        ui->row(ui->parent, "确认删除", NULL, CONFIRM_DELETE, 0);
    } else if (removal.phase == WAIT) {
        ui->row(ui->parent, "正在删除", NULL, 0, CUBE_ROW_INFO);
    } else if (removal.phase == DONE) {
        ui->row(ui->parent, remove_status(removal.result), NULL, 0, CUBE_ROW_INFO);
    }
}

static int32_t review_remove(const uint8_t *path, uint32_t length, uint32_t kind) {
    if (!length || length > sizeof(removal.path) || writing())
        return -1;
    int32_t result = host->open_page(host->owner, DELETE_PAGE);
    if (!result) {
        copy(removal.path, path, length);
        removal.length = length;
        removal.kind = kind;
        removal.phase = REVIEW;
    }
    return result;
}

/* Normalize common text whitespace and leave a complete UTF-8 prefix. */
static int text_content(uint8_t *bytes, uint32_t length, int limited, uint32_t *visible) {
    uint32_t written = 0;
    for (uint32_t i = 0; i < length;) {
        int width = utf8_sequence(bytes + i, length - i);
        if (width == -1 && limited)
            break;
        if (width <= 0 || bytes[i] == 0x7f ||
            (bytes[i] < 0x20 && bytes[i] != '\t' && bytes[i] != '\n' && bytes[i] != '\r') ||
            (width == 2 && bytes[i] == 0xc2 && bytes[i + 1] < 0xa0))
            return 0;
        i += (uint32_t)width;
    }
    for (uint32_t i = 0; i < length;) {
        int width = utf8_sequence(bytes + i, length - i);
        if (width < 0)
            break;
        if (bytes[i] == '\r') {
            bytes[written++] = '\n';
            i += 1u + (i + 1u < length && bytes[i + 1] == '\n');
        } else if (bytes[i] == '\t') {
            bytes[written++] = ' ';
            ++i;
        } else {
            copy(bytes + written, bytes + i, (uint32_t)width);
            written += (uint32_t)width;
            i += (uint32_t)width;
        }
    }
    bytes[written] = 0;
    *visible = written;
    return 1;
}

static void show_hex(const cube_ui_v1 *ui, const uint8_t *bytes, uint32_t length) {
    static const char hex[] = "0123456789ABCDEF";
    char output[256 * 3 + 1];
    uint32_t count = length > 256 ? 256 : length;
    uint32_t written = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (i != 0)
            output[written++] = i % 8 == 0 ? '\n' : ' ';
        output[written++] = hex[bytes[i] >> 4];
        output[written++] = hex[bytes[i] & 15];
    }
    output[written] = 0;
    ui->row(ui->parent, length > count ? "HEX · 前 256 字节" : "HEX", NULL, 0, CUBE_ROW_INFO);
    ui->row(ui->parent, output, NULL, 0, CUBE_ROW_TEXT);
}

static void render_preview(const cube_ui_v1 *ui) {
    if (ui->size < sizeof(cube_file_ui_v1) || selected_length > CUBE_DATA_RELATIVE_PATH_BYTES) {
        ui->row(ui->parent, "无法预览此文件", NULL, 0, CUBE_ROW_INFO);
        return;
    }
    const cube_file_ui_v1 *api = (const cube_file_ui_v1 *)ui;
    uint8_t bytes[CUBE_FILE_PREVIEW_BYTES];
    uint32_t capacity = preview_hex ? 257 : sizeof(bytes);
    int32_t length = api->read_preview(
        ui->owner, selected_path, selected_length, bytes, capacity);
    if (length < 0 || (uint32_t)length > capacity) {
        ui->row(ui->parent, "读取文件失败", NULL, 0, CUBE_ROW_INFO);
        return;
    }
    if (!length) {
        ui->row(ui->parent, "空文件", NULL, 0, CUBE_ROW_INFO);
        return;
    }

    int limited = (uint32_t)length == sizeof(bytes);
    uint32_t visible = 0;
    if (preview_hex || !text_content(bytes, (uint32_t)length - (uint32_t)limited, limited, &visible)) {
        show_hex(ui, bytes, (uint32_t)length);
        return;
    }
    if (limited)
        ui->row(ui->parent, "文本 · 前 2 KiB", NULL, 0, CUBE_ROW_INFO);
    if (visible)
        ui->row(ui->parent, (const char *)bytes, NULL, 0, CUBE_ROW_TEXT);
}

static int browsable(const cube_directory_entry_v1 *entry, uint32_t length) {
    if (!length || length >= CUBE_DIRECTORY_NAME_BYTES ||
        current.length + (current.length != 0) + length > sizeof(current.bytes))
        return 0;
    for (uint32_t n = 0; n < length; ++n)
        if (entry->name[n] < 0x20 || entry->name[n] == 0x7f)
            return 0;
    return 1;
}

static const char *read_page(const cube_directory_ui_v1 *api) {
    if (!pending)
        return NULL;
    pending = 0;
    cube_directory_entry_v1 page[CUBE_DIRECTORY_PAGE_ROWS];
    int32_t read = api->read_directory(
        api->ui.owner, requested.bytes, requested.length, requested.offset,
        page, CUBE_DIRECTORY_PAGE_ROWS);
    if (read < 0 || (uint32_t)read > CUBE_DIRECTORY_PAGE_ROWS)
        return "读取失败";
    if (!read && requested.offset) {
        has_next = 0;
        return "目录已变更，请刷新";
    }
    copy(current.bytes, requested.bytes, requested.length);
    current.length = requested.length;
    current.offset = requested.offset;
    has_next = read > ROWS;
    count = has_next ? ROWS : (uint32_t)read;
    for (uint32_t i = 0; i < count; ++i) {
        entries[i].kind = page[i].kind;
        copy(entries[i].name, page[i].name, sizeof(entries[i].name));
    }
    return NULL;
}

static int32_t render(uint32_t page, const cube_ui_v1 *ui) {
    if (!host || !ui || ui->abi != CUBE_ABI_V1 || ui->size < sizeof(cube_directory_ui_v1))
        return -1;

    const cube_file_actions_ui_v1 *actions = ui->size >= sizeof(cube_file_actions_ui_v1)
        ? (const cube_file_actions_ui_v1 *)ui : NULL;
    const cube_name_input_ui_v1 *input = ui->size >= sizeof(cube_name_input_ui_v1)
        ? (const cube_name_input_ui_v1 *)ui : NULL;
    if (actions)
        update_remove(page, actions);
    if (input)
        update_create(page, &input->directory);
    if (page == CREATE_PAGE && input)
        return render_creation(ui, input);
    if (page == DELETE_PAGE && actions) {
        render_removal(ui);
        return 0;
    }

    uint8_t path[sizeof(selected_path) + 6];
    if (page == PREVIEW_PAGE && selected_length) {
        render_preview(ui);
        return 0;
    }
    if (page == FILE_PAGE && selected_length) {
        const uint8_t *name = selected_path + selected_name;
        uint32_t length = selected_length - selected_name;
        ui->row(ui->parent, "文件名", display_name(name, length), 0, CUBE_ROW_INFO);
        ui->row(ui->parent, "路径", path_label(path, selected_path, selected_length), 0, CUBE_ROW_INFO);
        if (ui->size >= sizeof(cube_file_ui_v1) && selected_length <= CUBE_DATA_RELATIVE_PATH_BYTES) {
            ui->row(ui->parent, "查看内容", NULL, VIEW_CONTENTS, CUBE_ROW_LINK);
            ui->row(ui->parent, "查看 HEX", NULL, VIEW_HEX, CUBE_ROW_LINK);
        }
        if (actions && !writing() &&
            actions->can_remove(ui->owner, selected_path, selected_length, CUBE_DIRECTORY_FILE) == 1)
            ui->row(ui->parent, "删除文件", NULL, DELETE_ENTRY, 0);
        return 0;
    }
    if (page == FILE_PAGE) {
        ui->row(ui->parent, "文件已删除", NULL, 0, CUBE_ROW_INFO);
        return 0;
    }
    if (page != DIRECTORY_PAGE)
        return -1;

    const char *status = read_page((const cube_directory_ui_v1 *)ui);
    ui->row(ui->parent, "当前路径", path_label(path, current.bytes, current.length), 0, CUBE_ROW_INFO);
    if (status)
        ui->row(ui->parent, status, NULL, 0, CUBE_ROW_INFO);
    if (input && !writing() && !status &&
        input->directory.can_create_in(ui->owner, current.bytes, current.length) == 1)
        ui->row(ui->parent, "新建目录", NULL, CREATE_DIRECTORY, 0);
    if (current.length) {
        ui->row(ui->parent, "上一级", NULL, PARENT, 0);
        ui->row(ui->parent, "回到 /data", NULL, ROOT, 0);
        if (actions && !writing() &&
            actions->can_remove(ui->owner, current.bytes, current.length, CUBE_DIRECTORY_FOLDER) == 1)
            ui->row(ui->parent, "删除此目录", NULL, DELETE_ENTRY, 0);
    }
    ui->row(ui->parent, "刷新", NULL, REFRESH, 0);
    if (current.offset)
        ui->row(ui->parent, "上一页", NULL, PREVIOUS, 0);
    if (!count && !status)
        ui->row(ui->parent, "空目录", NULL, 0, CUBE_ROW_INFO);
    for (uint32_t i = 0; i < count; ++i) {
        const cube_directory_entry_v1 *entry = &entries[i];
        uint32_t length = name_length(entry->name);
        const char *kind = entry->kind == CUBE_DIRECTORY_FOLDER ? "目录"
                         : entry->kind == CUBE_DIRECTORY_FILE ? "文件" : "其他";
        int openable = (entry->kind == CUBE_DIRECTORY_FOLDER && browsable(entry, length))
                    || (entry->kind == CUBE_DIRECTORY_FILE && length < CUBE_DIRECTORY_NAME_BYTES);
        const char *name = length < CUBE_DIRECTORY_NAME_BYTES
            ? display_name(entry->name, length) : "无法显示名称";
        ui->row(ui->parent, name, kind,
                openable ? FIRST_ENTRY + i : 0, openable ? CUBE_ROW_MARQUEE : CUBE_ROW_INFO);
    }
    if (has_next)
        ui->row(ui->parent, "下一页", NULL, NEXT, 0);
    return 0;
}

static int32_t event(uint32_t page, uint32_t action) {
    if (!host)
        return -1;
    if (page == CREATE_PAGE)
        return edit_name(action);
    if (page == DIRECTORY_PAGE && action == CREATE_DIRECTORY && !pending && !writing()) {
        int32_t result = host->open_page(host->owner, CREATE_PAGE);
        if (result == 0) {
            creation.draft[0] = 0;
            creation.length = 0;
            creation.layout = creation.letters = CUBE_KEYS_LOWER;
            creation.phase = REVIEW;
        }
        return result;
    }
    if (page == DELETE_PAGE && removal.phase == REVIEW && action == CONFIRM_DELETE) {
        removal.phase = SUBMIT;
        host->redraw(host->owner);
        return 0;
    }
    if (action == DELETE_ENTRY) {
        if (page == FILE_PAGE)
            return review_remove(selected_path, selected_length, CUBE_DIRECTORY_FILE);
        if (page == DIRECTORY_PAGE && !pending)
            return review_remove(current.bytes, current.length, CUBE_DIRECTORY_FOLDER);
        return -1;
    }
    if (page == FILE_PAGE && selected_length && (action == VIEW_CONTENTS || action == VIEW_HEX)) {
        int32_t result = host->open_page(host->owner, PREVIEW_PAGE);
        if (!result)
            preview_hex = action == VIEW_HEX;
        return result;
    }
    if (page != DIRECTORY_PAGE || pending)
        return -1;
    queue_current(0);
    switch (action) {
    case REFRESH:
        break;
    case PARENT:
        move_to_parent(&requested);
        break;
    case ROOT:
        requested.length = 0;
        break;
    case PREVIOUS:
        if (current.offset < ROWS)
            return -1;
        requested.offset = current.offset - ROWS;
        break;
    case NEXT:
        if (!has_next || current.offset > UINT32_MAX - ROWS)
            return -1;
        requested.offset = current.offset + ROWS;
        break;
    default: {
        if (action < FIRST_ENTRY || action - FIRST_ENTRY >= count)
            return -1;
        uint32_t index = action - FIRST_ENTRY;
        const cube_directory_entry_v1 *entry = &entries[index];
        uint32_t length = name_length(entry->name);
        if (entry->kind == CUBE_DIRECTORY_FILE) {
            if (!length || length >= CUBE_DIRECTORY_NAME_BYTES)
                return -1;
            int32_t result = host->open_page(host->owner, FILE_PAGE);
            if (!result) {
                copy(selected_path, current.bytes, current.length);
                selected_name = current.length;
                if (selected_name)
                    selected_path[selected_name++] = '/';
                copy(selected_path + selected_name, entry->name, length + 1);
                selected_length = selected_name + length;
            }
            return result;
        }
        if (entry->kind != CUBE_DIRECTORY_FOLDER || !browsable(entry, length))
            return -1;
        if (requested.length)
            requested.bytes[requested.length++] = '/';
        copy(requested.bytes + requested.length, entry->name, length);
        requested.length += length;
        break;
    }
    }
    pending = 1;
    host->redraw(host->owner);
    return 0;
}

const cube_plugin_v1 cube_plugin = {
    .size = sizeof(cube_plugin_v1),
    .magic = CUBE_DESCRIPTOR_MAGIC,
    .abi = CUBE_ABI_V1,
    .id = "file_management",
    .page_count = 5 | CUBE_PLUGIN_DIRECTORY | CUBE_PLUGIN_FILE_ACTIONS,
    .activate = activate,
    .deactivate = deactivate,
    .title = title,
    .render = render,
    .event = event,
};
