/* SPDX-License-Identifier: Apache-2.0 */
#include "cube_plugin.h"

enum {
    DIRECTORY_PAGE,
    FILE_PAGE,
    ROWS = CUBE_DIRECTORY_PAGE_ROWS - 1,
    REFRESH = 1,
    PARENT,
    ROOT,
    PREVIOUS,
    NEXT,
    FIRST_ENTRY = 16,
};

typedef struct {
    uint8_t bytes[CUBE_DATA_RELATIVE_PATH_BYTES];
    uint32_t length;
    uint32_t offset;
} Location;

static const cube_host_v1 *host;
static Location current, requested;
static cube_directory_entry_v1 entries[CUBE_DIRECTORY_PAGE_ROWS];
static uint32_t count, selected;
static int pending, has_next;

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
    current.length = current.offset = count = selected = 0;
    has_next = 0;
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
    return page == FILE_PAGE ? "文件信息" : "文件管理";
}

static const char *display_name(const uint8_t *name, uint32_t length) {
    for (uint32_t i = 0; i < length;) {
        uint8_t first = name[i++];
        if (first >= 0x20 && first < 0x7f)
            continue;
        uint32_t rest = first >= 0xc2 && first <= 0xdf ? 1
                      : first >= 0xe0 && first <= 0xef ? 2
                      : first >= 0xf0 && first <= 0xf4 ? 3 : 0;
        if (!rest || length - i < rest)
            return "无法显示名称";
        uint8_t second = name[i];
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0)
            || (first == 0xf0 && second < 0x90) || (first == 0xf4 && second > 0x8f))
            return "无法显示名称";
        while (rest--) {
            if ((name[i++] & 0xc0) != 0x80)
                return "无法显示名称";
        }
    }
    return (const char *)name;
}

static const char *path_label(uint8_t *out, const uint8_t *leaf, uint32_t length) {
    uint32_t n = 5;
    copy(out, (const uint8_t *)"/data", n);
    if (current.length) {
        out[n++] = '/';
        copy(out + n, current.bytes, current.length);
        n += current.length;
    }
    if (length) {
        out[n++] = '/';
        copy(out + n, leaf, length);
        n += length;
    }
    out[n] = 0;
    return display_name(out, n);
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

    uint8_t path[sizeof(current.bytes) + CUBE_DIRECTORY_NAME_BYTES + 7];
    if (page == FILE_PAGE && selected < count) {
        const uint8_t *name = entries[selected].name;
        uint32_t length = name_length(name);
        ui->row(ui->parent, "文件名", display_name(name, length), 0, CUBE_ROW_INFO);
        ui->row(ui->parent, "路径", path_label(path, name, length), 0, CUBE_ROW_INFO);
        return 0;
    }
    if (page != DIRECTORY_PAGE)
        return -1;

    const char *status = read_page((const cube_directory_ui_v1 *)ui);
    ui->row(ui->parent, "当前路径", path_label(path, NULL, 0), 0, CUBE_ROW_INFO);
    if (status)
        ui->row(ui->parent, status, NULL, 0, CUBE_ROW_INFO);
    if (current.length) {
        ui->row(ui->parent, "上一级", NULL, PARENT, 0);
        ui->row(ui->parent, "回到 /data", NULL, ROOT, 0);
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
    if (!host || page != DIRECTORY_PAGE || pending)
        return -1;
    queue_current(0);
    switch (action) {
    case REFRESH:
        break;
    case PARENT:
        while (requested.length) {
            if (requested.bytes[--requested.length] == '/')
                break;
        }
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
        if (entry->kind == CUBE_DIRECTORY_FILE) {
            selected = index;
            return host->open_page(host->owner, FILE_PAGE);
        }
        uint32_t length = name_length(entry->name);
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
    .page_count = 2 | CUBE_PLUGIN_DIRECTORY,
    .activate = activate,
    .deactivate = deactivate,
    .title = title,
    .render = render,
    .event = event,
};
