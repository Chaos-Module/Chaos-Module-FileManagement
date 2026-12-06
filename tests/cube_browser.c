/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <string.h>

#include "cube_plugin.h"

static uint32_t action_for_next, action_for_photos, action_for_notes, action_for_parent;
static uint32_t action_for_refresh, last_page, redraws, reads;
static uint32_t action_for_contents, action_for_hex, preview_reads;
static int saw_error, nested_missing;
static int preview_sample, saw_empty, saw_preview_error, saw_preview_limit;
static uint32_t delete_entry, confirm_delete;
static uint32_t removals;
static int file_removed, remove_complete, saw_removed, saw_delete_pending, saw_nonempty;
static char last_path[48];
static char last_preview[CUBE_FILE_PREVIEW_BYTES];

static uint32_t row(uint32_t parent, const char *title, const char *subtitle,
                    uint32_t action, uint32_t flags) {
    assert(parent == 99 && title);
    if (flags & CUBE_ROW_TEXT) {
        size_t length = strlen(title);
        assert(length < sizeof(last_preview));
        memcpy(last_preview, title, length + 1);
    }
    if (!strcmp(title, "当前路径") || !strcmp(title, "路径")) {
        size_t length = strlen(subtitle);
        assert(length < sizeof(last_path));
        memcpy(last_path, subtitle, length + 1);
    } else if (!strcmp(title, "下一页"))
        action_for_next = action;
    else if (!strcmp(title, "photos"))
        action_for_photos = action;
    else if (!strcmp(title, "notes.txt"))
        action_for_notes = action;
    else if (!strcmp(title, "上一级"))
        action_for_parent = action;
    else if (!strcmp(title, "刷新"))
        action_for_refresh = action;
    else if (!strcmp(title, "读取失败"))
        saw_error = 1;
    else if (!strcmp(title, "查看内容"))
        action_for_contents = action;
    else if (!strcmp(title, "查看 HEX"))
        action_for_hex = action;
    else if (!strcmp(title, "空文件"))
        saw_empty = 1;
    else if (!strcmp(title, "读取文件失败"))
        saw_preview_error = 1;
    else if (!strcmp(title, "文本 · 前 2 KiB"))
        saw_preview_limit = 1;
    else if ((!strcmp(title, "删除文件") || !strcmp(title, "删除此目录")) && action)
        delete_entry = action;
    else if (!strcmp(title, "确认删除"))
        confirm_delete = action;
    else if (!strcmp(title, "正在删除"))
        saw_delete_pending = 1;
    else if (!strcmp(title, "目录非空，无法删除"))
        saw_nonempty = 1;
    else if (!strcmp(title, "已删除"))
        saw_removed = 1;
    return 1;
}

static int32_t read_preview(uint32_t owner, const uint8_t *path, uint32_t length,
                            uint8_t *output, uint32_t capacity) {
    assert(owner == 7 && length == 16 && !memcmp(path, "photos/notes.txt", length));
    assert(capacity == 257 || capacity == CUBE_FILE_PREVIEW_BYTES);
    ++preview_reads;
    switch (preview_sample) {
    case 1:
        memcpy(output, "X\0Y", 3);
        return 3;
    case 2:
        memset(output, 'a', capacity);
        memcpy(output + capacity - 2, "\xe5\x85", 2);
        return (int32_t)capacity;
    case 3:
        return 0;
    case 4:
        return -1;
    default: {
        static const char text[] = "测试\r\ntext\tend";
        memcpy(output, text, sizeof(text) - 1);
        return sizeof(text) - 1;
    }
    }
}

static void entry(cube_directory_entry_v1 *row, uint8_t kind, const char *name) {
    row->kind = kind;
    memset(row->name, 0, sizeof(row->name));
    memcpy(row->name, name, strlen(name) + 1);
}

static int32_t read_directory(uint32_t owner, const uint8_t *path, uint32_t length,
                             uint32_t offset, cube_directory_entry_v1 *rows,
                             uint32_t capacity) {
    assert(owner == 7 && capacity == 9);
    ++reads;
    if (!length && offset == 0) {
        for (uint32_t i = 0; i < 9; ++i)
            entry(&rows[i], CUBE_DIRECTORY_FOLDER, i == 0 ? "photos" : "directory");
        return 9;
    }
    if (!length && offset == 8) {
        entry(&rows[0], CUBE_DIRECTORY_FILE, "readme.txt");
        return 1;
    }
    assert(length == 6 && !memcmp(path, "photos", 6) && offset == 0);
    if (nested_missing)
        return -1;
    if (file_removed)
        return 0;
    entry(&rows[0], CUBE_DIRECTORY_FILE, "notes.txt");
    return 1;
}

static int32_t can_remove(uint32_t owner, const uint8_t *path, uint32_t length, uint32_t kind) {
    assert(owner == 7);
    return (kind == CUBE_DIRECTORY_FILE && length == 16 && !memcmp(path, "photos/notes.txt", length)) ||
           (kind == CUBE_DIRECTORY_FOLDER && length == 6 && !memcmp(path, "photos", length));
}

static int32_t remove_entry(uint32_t owner, const uint8_t *path, uint32_t length, uint32_t kind) {
    assert(can_remove(owner, path, length, kind));
    ++removals;
    remove_complete = 0;
    return 0;
}

static int32_t remove_result(uint32_t owner) {
    assert(owner == 7);
    if (!remove_complete)
        return 1;
    if (remove_complete == 39)
        return -39;
    file_removed = 1;
    return 0;
}

static int32_t open_page(uint32_t owner, uint32_t page) {
    assert(owner == 7);
    last_page = page;
    return 0;
}

static void redraw(uint32_t owner) {
    assert(owner == 7);
    ++redraws;
}

static void render(const cube_ui_v1 *ui, uint32_t page) {
    action_for_next = action_for_photos = action_for_notes = action_for_parent = 0;
    action_for_contents = action_for_hex = 0;
    delete_entry = confirm_delete = 0;
    last_preview[0] = 0;
    assert(cube_plugin.render(page, ui) == 0);
}

int main(void) {
    const cube_host_v1 host = {sizeof(host), CUBE_ABI_V1, 7, open_page, redraw};
    const cube_file_ui_v1 file_ui = {
        {{sizeof(file_ui), CUBE_ABI_V1, 7, 99, row}, read_directory}, read_preview,
    };
    const cube_directory_ui_v1 old_ui = {
        {sizeof(old_ui), CUBE_ABI_V1, 7, 99, row}, read_directory,
    };
    const cube_file_actions_ui_v1 write_ui = {
        {{{sizeof(write_ui), CUBE_ABI_V1, 7, 99, row}, read_directory}, read_preview},
        can_remove, remove_entry, remove_result,
    };
    const cube_ui_v1 *ui = &file_ui.directory.ui;
    assert(cube_plugin.activate(&host) == 0);
    render(ui, 0);
    assert(!strcmp(last_path, "/data") && action_for_next && action_for_photos);
    assert(cube_plugin.event(0, action_for_next) == 0);
    render(ui, 0);
    assert(!action_for_next && !action_for_photos);
    assert(cube_plugin.event(0, action_for_refresh) == 0);
    render(ui, 0);
    assert(action_for_photos && reads == 3);
    nested_missing = 1;
    assert(cube_plugin.event(0, action_for_photos) == 0);
    render(ui, 0);
    assert(saw_error && !strcmp(last_path, "/data") && action_for_photos);
    nested_missing = 0;
    assert(cube_plugin.event(0, action_for_photos) == 0);
    render(ui, 0);
    assert(!strcmp(last_path, "/data/photos") && action_for_notes);
    assert(cube_plugin.event(0, action_for_notes) == 0 && last_page == 1);
    render(&old_ui.ui, last_page);
    assert(!action_for_contents && !action_for_hex && preview_reads == 0);
    render(ui, last_page);
    assert(!strcmp(last_path, "/data/photos/notes.txt"));
    uint32_t auto_action = action_for_contents, hex_action = action_for_hex;
    assert(auto_action && hex_action);
    assert(cube_plugin.event(1, auto_action) == 0 && last_page == 2);
    render(ui, last_page);
    assert(!strcmp(last_preview, "测试\ntext end"));
    preview_sample = 1;
    render(ui, last_page);
    assert(!strcmp(last_preview, "58 00 59"));
    preview_sample = 2;
    render(ui, last_page);
    assert(saw_preview_limit && strlen(last_preview) == 2047);
    preview_sample = 3;
    render(ui, last_page);
    assert(saw_empty && !last_preview[0]);
    preview_sample = 4;
    render(ui, last_page);
    assert(saw_preview_error && !last_preview[0]);
    preview_sample = 0;
    assert(cube_plugin.event(1, hex_action) == 0);
    render(ui, last_page);
    assert(!strncmp(last_preview, "E6 B5 8B", 8));
    render(ui, 0);
    assert(cube_plugin.event(0, action_for_parent) == 0);
    render(ui, 0);
    assert(!strcmp(last_path, "/data") && !action_for_parent && redraws == 5);

    const cube_ui_v1 *write = &write_ui.files.directory.ui;
    render(write, 0);
    assert(!delete_entry && cube_plugin.event(0, action_for_photos) == 0);
    render(write, 0);
    assert(delete_entry && cube_plugin.event(0, delete_entry) == 0 && last_page == 3);
    render(write, 3);
    assert(!removals && confirm_delete && cube_plugin.event(3, confirm_delete) == 0);
    render(write, 3);
    assert(removals == 1 && saw_delete_pending);
    remove_complete = 39;
    render(write, 3);
    assert(saw_nonempty && removals == 1);

    render(write, 0);
    assert(cube_plugin.event(0, action_for_notes) == 0 && last_page == 1);
    render(ui, 1);
    assert(!delete_entry);
    render(write, 1);
    assert(delete_entry && cube_plugin.event(1, delete_entry) == 0 && last_page == 3);
    render(write, 3);
    assert(confirm_delete && removals == 1);
    render(write, 1);
    assert(removals == 1);  /* Back without confirmation. */
    assert(cube_plugin.event(1, delete_entry) == 0);
    render(write, 3);
    assert(cube_plugin.event(3, confirm_delete) == 0);
    render(write, 3);
    assert(removals == 2);
    remove_complete = 1;
    render(write, 3);
    assert(saw_removed && !confirm_delete);
    render(write, 0);
    assert(!action_for_notes && removals == 2);
    assert(cube_plugin.deactivate() == 0);
    assert(cube_plugin.event(0, action_for_refresh) != 0);
    return 0;
}
