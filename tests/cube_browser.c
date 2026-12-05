/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <string.h>

#include "cube_plugin.h"

static uint32_t action_for_next, action_for_photos, action_for_notes, action_for_parent;
static uint32_t action_for_refresh, last_page, redraws, reads;
static int saw_error, nested_missing;
static char last_path[48];

static uint32_t row(uint32_t parent, const char *title, const char *subtitle,
                    uint32_t action, uint32_t flags) {
    (void)flags;
    assert(parent == 99 && title);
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
    return 1;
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
    entry(&rows[0], CUBE_DIRECTORY_FILE, "notes.txt");
    return 1;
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

static void render(const cube_directory_ui_v1 *ui, uint32_t page) {
    action_for_next = action_for_photos = action_for_notes = action_for_parent = 0;
    assert(cube_plugin.render(page, &ui->ui) == 0);
}

int main(void) {
    const cube_host_v1 host = {sizeof(host), CUBE_ABI_V1, 7, open_page, redraw};
    const cube_directory_ui_v1 ui = {
        {sizeof(ui), CUBE_ABI_V1, 7, 99, row}, read_directory,
    };
    assert(cube_plugin.activate(&host) == 0);
    render(&ui, 0);
    assert(!strcmp(last_path, "/data") && action_for_next && action_for_photos);
    assert(cube_plugin.event(0, action_for_next) == 0);
    render(&ui, 0);
    assert(!action_for_next && !action_for_photos);
    assert(cube_plugin.event(0, action_for_refresh) == 0);
    render(&ui, 0);
    assert(action_for_photos && reads == 3);
    nested_missing = 1;
    assert(cube_plugin.event(0, action_for_photos) == 0);
    render(&ui, 0);
    assert(saw_error && !strcmp(last_path, "/data") && action_for_photos);
    nested_missing = 0;
    assert(cube_plugin.event(0, action_for_photos) == 0);
    render(&ui, 0);
    assert(!strcmp(last_path, "/data/photos") && action_for_notes);
    assert(cube_plugin.event(0, action_for_notes) == 0 && last_page == 1);
    render(&ui, last_page);
    assert(!strcmp(last_path, "/data/photos/notes.txt"));
    render(&ui, 0);
    assert(cube_plugin.event(0, action_for_parent) == 0);
    render(&ui, 0);
    assert(!strcmp(last_path, "/data") && !action_for_parent && redraws == 5);
    assert(cube_plugin.deactivate() == 0);
    assert(cube_plugin.event(0, action_for_refresh) != 0);
    return 0;
}
