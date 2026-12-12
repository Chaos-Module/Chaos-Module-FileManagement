/* SPDX-License-Identifier: Apache-2.0 */
#include "cube_plugin.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t actions[32], page, redraws, reads, image_reads, deletes;
static int nested_missing, read_failure, delete_failure, confirmation;
static int last_page_removed;
static uint64_t list_token;
static uint32_t list_offset;
static uint32_t list_depth, list_back, before, after;
static int large;
static int32_t window(uint32_t owner, uint32_t earlier, uint32_t later) {
  assert(owner == 7);
  before = earlier;
  after = later;
  return 0;
}
static const char *titles[32];
static char copies[32][400], values[32][400], panel_text[400];
static uint32_t rows;
static unsigned char data[1200];
static uint32_t data_size;
static const cube_host_v1 host;
static uint32_t row(uint32_t parent, const char *title, const char *value,
                    uint32_t action, uint32_t flags) {
  assert(parent == 99 && title && rows < 32);
  snprintf(copies[rows], sizeof(copies[rows]), "%s", title);
  titles[rows] = copies[rows];
  snprintf(values[rows], sizeof(values[rows]), "%s", value ? value : "");
  actions[rows] = action;
  ++rows;
  if (flags & CUBE_ROW_PANEL)
    snprintf(panel_text, sizeof(panel_text), "%s", title);
  return 1;
}
static unsigned pairs;
static int32_t pair(uint32_t owner, const char *left, uint32_t a,
                    const char *right, uint32_t b) {
  assert(owner == 7);
  ++pairs;
  row(99, left, NULL, a, 0);
  row(99, right, NULL, b, 0);
  return 0;
}
static uint32_t action(const char *title) {
  for (uint32_t i = 0; i < rows; ++i)
    if (!strcmp(titles[i], title))
      return actions[i];
  fprintf(stderr, "missing %s page %u rows %u\n", title, page, rows);
  for (uint32_t i = 0; i < rows; ++i)
    fprintf(stderr, "%s\n", titles[i]);
  assert(0);
  return 0;
}
static int has(const char *title) {
  for (uint32_t i = 0; i < rows; ++i)
    if (!strcmp(titles[i], title))
      return 1;
  return 0;
}
static void entry(cube_directory_entry_v1 *out, uint8_t kind,
                  const char *name) {
  memset(out, 0, sizeof(*out));
  out->kind = kind;
  memcpy(out->name, name, strlen(name) + 1);
}
static int32_t directory(uint32_t owner, const uint8_t *path, uint32_t length,
                         uint32_t offset, cube_directory_entry_v1 *out,
                         uint32_t capacity) {
  assert(owner == 7 && capacity == 9);
  ++reads;
  if (large && !length) {
    assert(offset <= 32);
    if (large == 2 && offset == 24)
      return -5;
    uint32_t n = offset == 32 ? 1 : capacity;
    for (uint32_t i = 0; i < n; ++i) {
      char name[] = "record-00";
      name[7] += (char)((offset + i) / 10);
      name[8] += (char)((offset + i) % 10);
      entry(out + i, CUBE_DIRECTORY_FILE, name);
    }
    return (int32_t)n;
  }
  if (!length && !offset) {
    for (uint32_t i = 0; i < 9; ++i)
      entry(out + i, CUBE_DIRECTORY_FOLDER, i ? "folder" : "photos");
    return 9;
  }
  if (!length && offset == 8) {
    if (last_page_removed)
      return 0;
    entry(out, CUBE_DIRECTORY_FILE, "readme.txt");
    entry(out + 1, CUBE_DIRECTORY_FOLDER, "photos");
    return 2;
  }
  assert(length == 6 && !memcmp(path, "photos", 6) && !offset);
  if (nested_missing)
    return -5;
  if (deletes)
    return 0;
  if (large == 3) {
    entry(out, CUBE_DIRECTORY_FILE, "非常非常非常长的文件名有中文和english1234567890.txt");
    return 1;
  }
  entry(out, CUBE_DIRECTORY_FILE, "notes.txt");
  return 1;
}
static void check_path(uint32_t owner, const uint8_t *path, uint32_t length) {
  assert(owner == 7 && length == 16 &&
         !memcmp(path, "photos/notes.txt", length));
}
static int32_t read_at(uint32_t owner, const uint8_t *path, uint32_t length,
                       uint32_t offset, uint8_t *output, uint32_t capacity) {
  check_path(owner, path, length);
  if (read_failure)
    return -5;
  if (offset >= data_size)
    return 0;
  uint32_t size = data_size - offset;
  if (size > capacity)
    size = capacity;
  memcpy(output, data + offset, size);
  return (int32_t)size;
}
static int32_t preview(uint32_t owner, const uint8_t *path, uint32_t length,
                       uint8_t *output, uint32_t capacity) {
  return read_at(owner, path, length, 0, output, capacity);
}
static int32_t image(uint32_t owner, const uint8_t *path, uint32_t length) {
  check_path(owner, path, length);
  ++image_reads;
  return read_failure ? -22 : 0;
}
static uint32_t confirm_action;
static int32_t confirm(uint32_t owner, const uint8_t *path, uint32_t length,
                       uint32_t action) {
  check_path(owner, path, length);
  confirm_action = action;
  return 0;
}
static int32_t remove_file(uint32_t owner, const uint8_t *path,
                           uint32_t length) {
  check_path(owner, path, length);
  assert(confirmation);
  confirmation = 0;
  if (delete_failure)
    return -5;
  ++deletes;
  return 0;
}
static int32_t navigate(uint32_t owner, uint32_t mode) {
  assert(owner == 7 && (mode == 1 || mode == 2));
  page = mode == 2 ? 0 : 1;
  return 0;
}
static int32_t open_page(uint32_t owner, uint32_t next) {
  assert(owner == 7 && next < 6);
  page = next;
  return 0;
}
static void redraw(uint32_t owner) {
  assert(owner == 7);
  ++redraws;
}
static const cube_host_v1 host = {
    .size = sizeof(host), .abi = CUBE_ABI_V1, .owner = 7,
    .open_page = open_page, .redraw = redraw};
static const cube_file_tools_ui_v1 tools = {
    {{{sizeof(tools), CUBE_ABI_V1, 7, 99, row}, directory}, preview},
    read_at,
    image,
    confirm,
    remove_file,
    navigate};
static const cube_ui_v1 *ui = &tools.file.directory.ui;
static int32_t identify_list(uint32_t owner, uint32_t low, uint32_t high,
                             uint32_t offset) {
  assert(owner == 7);
  list_token = ((uint64_t)high << 32) | low;
  list_offset = offset;
  return 0;
}
static int32_t list_navigation(uint32_t owner, uint32_t depth, uint32_t back) {
  assert(owner == 7);
  list_depth = depth;
  list_back = back;
  return 0;
}
static void render(void) {
  rows = 0;
  panel_text[0] = 0;
  assert(cube_plugin.render(page, ui) == 0);
}
static void click(const char *title) {
  uint32_t code = action(title);
  assert(code);
  assert(cube_plugin.event(page, code) == 0);
  render();
}
static void reopen(const char *title) {
  page = 1;
  render();
  click(title);
}
int main(void) {
  assert(cube_plugin.activate(&host) == 0);
  render();
  assert(has("当前路径"));
  click("下一页");
  assert(!has("下一页"));
  click("刷新");
  click("上一页");
  cube_list_navigation_ui_v1 current_ui = {
      .list.identify_list = identify_list,
      .list_navigation = list_navigation,
  };
  cube_page_layout_ui_v1 *layout =
      &current_ui.list.controls.input.chinese.keyboard.layout;
  layout->file = tools;
  cube_ui_v1 *base = &layout->file.file.directory.ui;
  base->size = sizeof(current_ui);
  ui = base;
  render();
  uint64_t root_token = list_token;
  assert(list_depth == 0 && list_back == 0);
  cube_scrolling_ui_v1 modern = {0};
  modern.preferences.candidates.navigation = current_ui;
  modern.list_window = window;
  cube_ui_v1 *wide = &modern.preferences.candidates.navigation.list.controls
                         .input.chinese.keyboard.layout.file.file.directory.ui;
  wide->size = sizeof(modern);
  ui = wide;
  click("刷新");
  assert(has("readme.txt") && !has("下一页") && !has("上一页"));
  assert(!before && !after);
  large = 1;
  click("刷新");
  assert(has("record-00") && has("record-23") && !has("record-24"));
  uint32_t start_reads = reads;
  assert(!before && after && !cube_plugin.event(page, after));
  render();
  assert(before && after && list_offset == 8 && reads == start_reads + 1);
  assert(has("record-08") && has("record-31") && !has("record-00"));
  assert(!cube_plugin.event(page, after));
  render();
  assert(before && !after && list_offset == 16 && has("record-32"));
  assert(!cube_plugin.event(page, before));
  render();
  assert(before && after && list_offset == 8 && has("record-31"));
  assert(!cube_plugin.event(page, before));
  render();
  assert(!before && after && list_offset == 0 && reads == start_reads + 4);
  large = 2;
  assert(!cube_plugin.event(page, after));
  render();
  render();
  assert(has("读取失败") && has("record-00") && has("record-23"));
  large = 0;
  ui = base;
  click("刷新");
  click("下一页");
  assert(list_token == root_token && list_offset == 8);
  click("刷新");
  assert(has("readme.txt") && list_offset == 8);
  nested_missing = 1;
  click("photos");
  assert(has("读取失败") && list_token == root_token && list_offset == 8);
  nested_missing = 0;
  click("photos");
  assert(list_token != root_token && list_offset == 0);
  assert(list_depth == 1 && list_back == action("上一级"));
  current_ui.list.controls.action_pair = pair;
  render();
  assert(action("上一级") == list_back && has("根目录") && has("刷新") && pairs == 1);
  assert(cube_plugin.event(page, list_back) == 0);
  render();
  assert(has("readme.txt") && list_token == root_token && list_offset == 8);
  click("photos");
  click("根目录");
  assert(list_token == root_token && list_offset == 0 && !has("根目录"));
  click("下一页");
  last_page_removed = 1;
  click("刷新");
  assert(!has("readme.txt") && list_token == root_token && list_offset == 0);
  ui = &tools.file.directory.ui;
  click("photos");
  large = 3;
  click("刷新");
  assert(strstr(titles[rows - 1], "…") && strstr(titles[rows - 1], ".txt"));
  click(titles[rows - 1]);
  assert(!strcmp(values[0], "非常非常非常长的文件名有中文和english1234567890.txt"));
  page = 0;
  large = 0;
  render();
  click("刷新");
  click("notes.txt");
  assert(page == 1 && has("文件名") && has("删除文件"));
  const cube_directory_ui_v1 old = {{sizeof(old), CUBE_ABI_V1, 7, 99, row},
                                    directory};
  rows = 0;
  assert(cube_plugin.render(1, &old.ui) == 0);
  assert(has("宿主不支持文件查看操作"));
  render();
  memset(data, 'a', sizeof(data));
  memcpy(data + 254, "\xe6\xb5\x8b\xe8\xaf\x95", 6);
  data_size = 700;
  click("查看文件(文本)");
  assert(page == 2 && strstr(panel_text, "测") && !strstr(panel_text, "试"));
  ui = base;
  unsigned previous_pairs = pairs;
  render();
  assert(!has("返回") && !has("路径") && pairs == previous_pairs + 1 && !action("上一页"));
  uint64_t preview_token = list_token;
  char first[400];
  snprintf(first, sizeof(first), "%s", panel_text);
  click("下一页");
  assert(!strncmp(panel_text, "试", 3));
  assert(list_token == preview_token && list_offset == 1);
  click("上一页");
  assert(!strcmp(first, panel_text));
  data_size = 0;
  render();
  assert(!strcmp(panel_text, "空文件"));
  data_size = 3;
  memcpy(data, "X\0Y", 3);
  render();
  assert(strstr(panel_text, "非 UTF-8"));
  memcpy(data, "\xef\xbb\xbfline\r\nnext\tend", 17);
  data_size = 17;
  render();
  assert(!strcmp(panel_text, "line\nnext end"));
  read_failure = 1;
  render();
  assert(!strcmp(panel_text, "读取文件失败"));
  read_failure = 0;
  for (uint32_t i = 0; i < 100; ++i)
    data[i] = (uint8_t)i;
  data_size = 100;
  reopen("查看文件(HEX)");
  assert(page == 4 && strstr(panel_text, "00000000") &&
         strstr(panel_text, "00 01 02 03"));
  click("下一页");
  assert(strstr(panel_text, "00000020") && strstr(panel_text, "20 21 22 23"));
  click("下一页");
  click("下一页");
  assert(!action("下一页"));
  reopen("查看文件(图片)");
  assert(page == 3 && image_reads == 1);
  read_failure = 1;
  render();
  assert(strstr(panel_text, "无法查看图片"));
  read_failure = 0;
  reopen("删除文件");
  assert(page == 5 && confirm_action && !deletes);
  assert(cube_plugin.event(page, 11) == 0);
  render();
  assert(page == 1 && !deletes);
  reopen("删除文件");
  delete_failure = 1;
  confirmation = 1;
  assert(cube_plugin.event(5, confirm_action) == 0);
  render();
  assert(has("删除失败，文件未移除") && !deletes);
  delete_failure = 0;
  confirmation = 1;
  assert(cube_plugin.event(5, confirm_action) == 0);
  render();
  assert(page == 0 && deletes == 1);
  render();
  assert(has("已删除文件") && has("空目录"));
  assert(reads > 0 && redraws > 0);
  assert(cube_plugin.deactivate() == 0);
  assert(cube_plugin.event(0, 1) < 0);
  puts("Cube file browser: pagination/UTF-8 boundaries/HEX/image/delete "
       "confirmation passed");
  return 0;
}
