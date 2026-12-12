/* SPDX-License-Identifier: Apache-2.0 */
#include "cube_plugin.h"

enum {
  DIRECTORY_PAGE,
  FILE_PAGE,
  TEXT_PAGE,
  IMAGE_PAGE,
  HEX_PAGE,
  DELETE_PAGE
};
enum {
  REFRESH = 1,
  PARENT,
  ROOT,
  PREVIOUS,
  NEXT,
  VIEW_CONTENTS,
  VIEW_HEX,
  VIEW_IMAGE,
  DELETE_FILE,
  CONFIRM_DELETE,
  BACK,
  PREVIEW_PREVIOUS,
  PREVIEW_NEXT,
  FIRST_ENTRY = 16,
  ROWS = CUBE_DIRECTORY_PAGE_ROWS - 1,
  WINDOW = 3 * ROWS,
  TEXT_BYTES = 256,
  HEX_BYTES = 32,
};
typedef struct {
  uint8_t bytes[CUBE_DATA_RELATIVE_PATH_BYTES];
  uint32_t length, offset;
} Location;
static const cube_host_v1 *host;
static Location current, requested;
/* Every successful descent records the page of its direct parent. */
static uint32_t parent_offsets[CUBE_DATA_RELATIVE_PATH_BYTES + 1];
/* A spare lookahead slot keeps the record after each eight-row batch.
 * Fill the inactive bank so an I/O error never changes the rows under a tap. */
static cube_directory_entry_v1 records[2][WINDOW + 1];
static cube_directory_entry_v1 *entries = records[0];
static int edge;
static uint8_t selected_path[CUBE_DATA_RELATIVE_PATH_BYTES + 1 +
                             CUBE_DIRECTORY_NAME_BYTES];
static uint32_t count, selected_length, selected_name, preview_page;
static int pending, has_next, preview_next, navigation, delete_pending;
static int fall_back_to_first_page;
static const char *notice;

static void copy(uint8_t *out, const uint8_t *in, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i)
    out[i] = in[i];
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
  fall_back_to_first_page = 0;
  edge = 0;
}
static void reset(void) {
  current.length = current.offset = count = selected_length = preview_page = 0;
  preview_next = has_next = navigation = delete_pending = 0;
  notice = NULL;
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
  switch (page) {
  case TEXT_PAGE:
    return "文本查看";
  case IMAGE_PAGE:
    return "图片查看";
  case HEX_PAGE:
    return "HEX查看";
  case DELETE_PAGE:
    return "删除文件";
  default:
    return "文件管理";
  }
}
static int utf8_sequence(const uint8_t *bytes, uint32_t length) {
  uint8_t first = bytes[0];
  if (first < 0x80)
    return 1;
  uint32_t rest = first >= 0xc2 && first <= 0xdf   ? 1
                  : first >= 0xe0 && first <= 0xef ? 2
                  : first >= 0xf0 && first <= 0xf4 ? 3
                                                   : 0;
  if (!rest)
    return 0;
  if (length > 1) {
    uint8_t b = bytes[1];
    if ((first == 0xe0 && b < 0xa0) || (first == 0xed && b >= 0xa0) ||
        (first == 0xf0 && b < 0x90) || (first == 0xf4 && b > 0x8f))
      return 0;
  }
  for (uint32_t i = 1; i <= rest && i < length; ++i)
    if ((bytes[i] & 0xc0) != 0x80)
      return 0;
  return length <= rest ? -1 : (int)rest + 1;
}
static const char *display_name(const uint8_t *name, uint32_t length) {
  for (uint32_t i = 0; i < length;) {
    int n = utf8_sequence(name + i, length - i);
    if (name[i] < 0x20 || name[i] == 0x7f || n <= 0)
      return "无法显示名称";
    i += (uint32_t)n;
  }
  return (const char *)name;
}
static const char *path_label(uint8_t *out, const uint8_t *path,
                              uint32_t length) {
  uint32_t n = 5;
  copy(out, (const uint8_t *)"/data", n);
  if (length) {
    out[n++] = '/';
    copy(out + n, path, length);
    n += length;
  }
  out[n] = 0;
  return display_name(out, n);
}
static int browsable(const cube_directory_entry_v1 *entry, uint32_t length) {
  if (!length || length >= CUBE_DIRECTORY_NAME_BYTES ||
      current.length + (current.length != 0) + length > sizeof(current.bytes))
    return 0;
  for (uint32_t i = 0; i < length; ++i)
    if (entry->name[i] < 0x20 || entry->name[i] == 0x7f)
      return 0;
  return 1;
}
static void info(const cube_ui_v1 *ui, const char *title, const char *value) {
  ui->row(ui->parent, title, value, 0, CUBE_ROW_INFO);
}
static void panel(const cube_ui_v1 *ui, const char *text) {
  ui->row(ui->parent, text, NULL, 0, CUBE_ROW_PANEL | CUBE_ROW_INFO);
}
static void hex_number(char *out, uint32_t value) {
  static const char hex[] = "0123456789ABCDEF";
  for (uint32_t i = 0; i < 8; ++i)
    out[i] = hex[(value >> (28 - i * 4)) & 15];
}
static void page_label(char *out, uint32_t offset) {
  static const uint8_t label[] = "偏移 0x";
  copy((uint8_t *)out, label, sizeof(label) - 1);
  hex_number(out + sizeof(label) - 1, offset);
  out[sizeof(label) + 7] = 0;
}
static int pair(const cube_ui_v1 *ui, const char *left, uint32_t a,
                const char *right, uint32_t b) {
  if (ui->size < sizeof(cube_controls_ui_v1))
    return 0;
  const cube_controls_ui_v1 *controls = (const cube_controls_ui_v1 *)ui;
  return controls->action_pair &&
         controls->action_pair(ui->owner, left, a, right, b) == 0;
}

/* Preserve the two ends of a long name, including the extension. This
 * buffer is only for the row label. The opened path always uses raw bytes. */
static const char *row_name(const uint8_t *name, uint32_t length,
                            uint8_t *shortened) {
  const char *valid = display_name(name, length);
  if (valid != (const char *)name)
    return valid;
  uint32_t first = 0, tail = length, cells = 0;
  while (first < length) {
    uint32_t n = (uint32_t)utf8_sequence(name + first, length - first);
    cells += n == 1 ? 1 : 2;
    if (cells > 15)
      break;
    first += n;
  }
  cells = 0;
  while (tail > first && cells < 9) {
    --tail;
    while (tail > first && (name[tail] & 0xc0) == 0x80)
      --tail;
    cells += name[tail] < 0x80 ? 1 : 2;
  }
  if (tail == first)
    return valid;
  copy(shortened, name, first);
  copy(shortened + first, (const uint8_t *)"…", 3);
  copy(shortened + first + 3, name + tail, length - tail);
  shortened[first + 3 + length - tail] = 0;
  return (const char *)shortened;
}

static void render_text(const cube_file_tools_ui_v1 *api) {
  const cube_ui_v1 *ui = &api->file.directory.ui;
  uint8_t bytes[TEXT_BYTES + 8], output[TEXT_BYTES + 8];
  uint32_t base = preview_page * TEXT_BYTES, lookbehind = base ? 3 : 0;
  int32_t length = api->read_at(ui->owner, selected_path, selected_length,
                                base - lookbehind, bytes, sizeof(bytes));
  preview_next = 0;
  if (length < 0 || (uint32_t)length > sizeof(bytes)) {
    panel(ui, "读取文件失败");
    return;
  }
  uint32_t end = (uint32_t)length, i = lookbehind, written = 0;
  if (i > end) {
    panel(ui, "文件已变更，请返回刷新");
    return;
  }
  if (!base && end >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb &&
      bytes[2] == 0xbf)
    i = 3;
  if (base) {
    while (i < end && (bytes[i] & 0xc0) == 0x80)
      ++i;
    if (i < end && i && bytes[i] == '\n' && bytes[i - 1] == '\r')
      ++i;
  }
  while (i < end && i < lookbehind + TEXT_BYTES) {
    int width = utf8_sequence(bytes + i, end - i);
    if (width <= 0 || bytes[i] == 0x7f ||
        (bytes[i] < 0x20 && bytes[i] != '\n' && bytes[i] != '\r' &&
         bytes[i] != '\t') ||
        (width == 2 && bytes[i] == 0xc2 && bytes[i + 1] < 0xa0)) {
      panel(ui, "非 UTF-8 文本，请使用 HEX 查看");
      return;
    }
    if (bytes[i] == '\r') {
      output[written++] = '\n';
      i += 1u + (i + 1u < end && bytes[i + 1] == '\n');
    } else if (bytes[i] == '\t') {
      output[written++] = ' ';
      ++i;
    } else {
      copy(output + written, bytes + i, (uint32_t)width);
      written += (uint32_t)width;
      i += (uint32_t)width;
    }
  }
  output[written] = 0;
  preview_next = i < end && base + TEXT_BYTES < CUBE_FILE_LIMIT;
  panel(ui, written ? (const char *)output : "空文件");
  if (i < end && base + TEXT_BYTES >= CUBE_FILE_LIMIT)
    info(ui, "达到查看上限", "最多查看前 1 MiB");
}
static void render_hex(const cube_file_tools_ui_v1 *api) {
  const cube_ui_v1 *ui = &api->file.directory.ui;
  uint8_t bytes[HEX_BYTES + 1];
  char output[240];
  uint32_t offset = preview_page * HEX_BYTES;
  int32_t length = api->read_at(ui->owner, selected_path, selected_length,
                                offset, bytes, sizeof(bytes));
  preview_next = 0;
  if (length < 0 || (uint32_t)length > sizeof(bytes)) {
    panel(ui, "读取文件失败");
    return;
  }
  if (!length) {
    panel(ui, "空文件");
    return;
  }
  uint32_t size = (uint32_t)length > HEX_BYTES ? HEX_BYTES : (uint32_t)length,
           w = 0;
  static const char hex[] = "0123456789ABCDEF";
  hex_number(output, offset);
  w = 8;
  output[w++] = '\n';
  for (uint32_t i = 0; i < size; i += 4) {
    for (uint32_t j = 0; j < 4; ++j) {
      if (i + j < size) {
        output[w++] = hex[bytes[i + j] >> 4];
        output[w++] = hex[bytes[i + j] & 15];
      } else {
        output[w++] = ' ';
        output[w++] = ' ';
      }
      output[w++] = ' ';
    }
    output[w++] = ' ';
    for (uint32_t j = 0; j < 4 && i + j < size; ++j)
      output[w++] =
          bytes[i + j] >= 32 && bytes[i + j] < 127 ? (char)bytes[i + j] : '.';
    output[w++] = '\n';
  }
  output[w] = 0;
  preview_next =
      (uint32_t)length > size && offset + HEX_BYTES < CUBE_FILE_LIMIT;
  panel(ui, output);
  if ((uint32_t)length > size && offset + HEX_BYTES >= CUBE_FILE_LIMIT)
    info(ui, "达到查看上限", "最多查看前 1 MiB");
}
static void retain(cube_directory_entry_v1 *out,
                   const cube_directory_entry_v1 *in, uint32_t length) {
  copy((uint8_t *)out, (const uint8_t *)in, length * sizeof(*out));
}

static const char *read_page(const cube_directory_ui_v1 *api, int continuous) {
  if (!pending)
    return NULL;
  pending = 0;
  cube_directory_entry_v1 *next = entries == records[0] ? records[1] : records[0];
  uint32_t limit = continuous ? WINDOW : ROWS;
  uint32_t used = 0;
  int more = 0;
  if (continuous && edge == NEXT && count == WINDOW) {
    used = WINDOW - ROWS;
    retain(next, entries + ROWS, used);
  }
  while (used < limit) {
    if (requested.offset > UINT32_MAX - used)
      return "读取失败";
    int32_t read = api->read_directory(api->ui.owner, requested.bytes,
        requested.length, requested.offset + used, next + used,
        CUBE_DIRECTORY_PAGE_ROWS);
    if (read < 0 || (uint32_t)read > CUBE_DIRECTORY_PAGE_ROWS)
      return "读取失败";
    if (!read && !used && requested.offset && fall_back_to_first_page) {
      requested.offset = 0;
      continue;
    }
    if (!read && (requested.offset || used))
      return "目录已变更，请刷新";
    more = read > ROWS;
    used += more ? ROWS : (uint32_t)read;
    if (!more)
      break;
    if (continuous && edge == PREVIOUS && count >= WINDOW - ROWS) {
      retain(next + used, entries, WINDOW - ROWS);
      more = count > WINDOW - ROWS || has_next;
      used = WINDOW;
    }
  }
  if (requested.length > current.length)
    parent_offsets[current.length] = current.offset;
  copy(current.bytes, requested.bytes, requested.length);
  current.length = requested.length;
  current.offset = requested.offset;
  entries = next;
  has_next = more;
  count = used;
  return NULL;
}

static void identify_list(const cube_ui_v1 *ui, const uint8_t *path,
                          uint32_t length, uint32_t offset) {
  if (ui->size < sizeof(cube_list_ui_v1))
    return;
  const cube_list_ui_v1 *list = (const cube_list_ui_v1 *)ui;
  uint64_t token = UINT64_C(14695981039346656037);
  for (uint32_t i = 0; i < length; ++i) {
    token ^= path[i];
    token *= UINT64_C(1099511628211);
  }
  list->identify_list(ui->owner, (uint32_t)token, (uint32_t)(token >> 32),
                      offset);
}

static int32_t render(uint32_t page, const cube_ui_v1 *ui) {
  if (!host || !ui || ui->abi != CUBE_ABI_V1 ||
      ui->size < sizeof(cube_directory_ui_v1))
    return -1;
  const cube_file_tools_ui_v1 *api = ui->size >= sizeof(cube_file_tools_ui_v1)
                                         ? (const cube_file_tools_ui_v1 *)ui
                                         : NULL;
  if (navigation && api) {
    int mode = navigation;
    navigation = 0;
    return api->navigate(ui->owner, (uint32_t)mode);
  }
  if (page == DELETE_PAGE && selected_length && api) {
    if (delete_pending) {
      delete_pending = 0;
      int32_t status =
          api->remove_file(ui->owner, selected_path, selected_length);
      if (status == 0) {
        notice = "已删除文件";
        selected_length = 0;
        queue_current(current.offset);
        fall_back_to_first_page = 1;
        pending = 1;
        return api->navigate(ui->owner, 2);
      }
      notice = "删除失败，文件未移除";
    }
    int32_t status = api->confirm_delete(ui->owner, selected_path,
                                         selected_length, CONFIRM_DELETE);
    if (notice) {
      info(ui, notice, NULL);
    }
    return status;
  }
  if (page != DIRECTORY_PAGE && selected_length) {
    if (page == FILE_PAGE) {
      uint8_t absolute[sizeof(selected_path) + 6];
      info(ui, "文件名", display_name(selected_path + selected_name,
                                     selected_length - selected_name));
      if (api && selected_length <= CUBE_DATA_RELATIVE_PATH_BYTES) {
        ui->row(ui->parent, "查看文件(文本)", NULL, VIEW_CONTENTS, CUBE_ROW_LINK);
        ui->row(ui->parent, "查看文件(图片)", NULL, VIEW_IMAGE, CUBE_ROW_LINK);
        ui->row(ui->parent, "查看文件(HEX)", NULL, VIEW_HEX, CUBE_ROW_LINK);
      } else {
        info(ui, "宿主不支持文件查看操作", NULL);
      }
      info(ui, "路径", path_label(absolute, selected_path, selected_length));
      if (api && selected_length <= CUBE_DATA_RELATIVE_PATH_BYTES)
        ui->row(ui->parent, "删除文件", NULL, DELETE_FILE, CUBE_ROW_LINK);
      return 0;
    }
    if (!api)
      return -1;
    if (page == IMAGE_PAGE) {
      int32_t status =
          api->show_image(ui->owner, selected_path, selected_length);
      if (status < 0)
        panel(ui, status == -27   ? "图片超过 256 KiB"
                  : status == -12 ? "图片内存不足"
                                  : "无法查看图片\n支持 PNG / JPEG / "
                                    "BMP\n尺寸最多 1024，像素最多 262144");
      return 0;
    }
    if (page == TEXT_PAGE)
      render_text(api);
    else if (page == HEX_PAGE)
      render_hex(api);
    else
      return -1;
    identify_list(ui, selected_path, selected_length, preview_page);
    char location[32];
    page_label(location,
               preview_page * (page == TEXT_PAGE ? TEXT_BYTES : HEX_BYTES));
    if (preview_page || preview_next) {
      info(ui, location, NULL);
      if (!pair(ui, "上一页", preview_page ? PREVIEW_PREVIOUS : 0,
                "下一页", preview_next ? PREVIEW_NEXT : 0)) {
        ui->row(ui->parent, "上一页", NULL, preview_page ? PREVIEW_PREVIOUS : 0,
                preview_page ? 0 : CUBE_ROW_INFO);
        ui->row(ui->parent, "下一页", NULL, preview_next ? PREVIEW_NEXT : 0,
                preview_next ? 0 : CUBE_ROW_INFO);
      }
    }
    return 0;
  }
  if (page != DIRECTORY_PAGE)
    return -1;
  uint8_t absolute[sizeof(selected_path) + 6];
  const cube_scrolling_ui_v1 *scroll = ui->size >= sizeof(cube_scrolling_ui_v1)
      ? (const cube_scrolling_ui_v1 *)ui : NULL;
  int continuous = scroll && scroll->list_window;
  const char *status = read_page((const cube_directory_ui_v1 *)ui, continuous);
  identify_list(ui, current.bytes, current.length, current.offset);
  const char *path = path_label(absolute, current.bytes, current.length);
  if (current.length)
    ui->row(ui->parent, "上一级", path, PARENT, CUBE_ROW_LINK);
  else
    info(ui, "当前路径", path);
  if (notice) {
    info(ui, notice, NULL);
    notice = NULL;
  }
  if (status)
    info(ui, status, NULL);
  /* The header and swipe already go up one folder on modern hosts. */
  if (!current.length || ui->size < sizeof(cube_list_navigation_ui_v1) ||
      !pair(ui, "回到 /data", ROOT, "刷新", REFRESH)) {
    if (current.length) {
      ui->row(ui->parent, "回到 /data", NULL, ROOT, 0);
    }
    ui->row(ui->parent, "刷新", NULL, REFRESH, 0);
  }
  /* A failed edge read is replayed once on the host's full error redraw. */
  if (continuous && status && edge) {
    notice = status;
    return 0;
  }
  int streaming = continuous && count &&
      scroll->list_window(ui->owner, current.offset ? PREVIOUS : 0,
                          has_next ? NEXT : 0) == 0;
  if (!streaming && current.offset)
    ui->row(ui->parent, "上一页", NULL, PREVIOUS, 0);
  if (!count && !status)
    info(ui, "空目录", NULL);
  for (uint32_t i = 0; i < count; ++i) {
    const cube_directory_entry_v1 *entry = &entries[i];
    uint32_t length = name_length(entry->name);
    const char *kind = entry->kind == CUBE_DIRECTORY_FOLDER ? "目录"
                       : entry->kind == CUBE_DIRECTORY_FILE ? "文件"
                                                            : "其他";
    int openable =
        (entry->kind == CUBE_DIRECTORY_FOLDER && browsable(entry, length)) ||
        (entry->kind == CUBE_DIRECTORY_FILE &&
         length < CUBE_DIRECTORY_NAME_BYTES);
    uint8_t shortened[CUBE_DIRECTORY_NAME_BYTES + 4];
    ui->row(ui->parent,
            length < CUBE_DIRECTORY_NAME_BYTES
                ? (openable ? row_name(entry->name, length, shortened)
                            : display_name(entry->name, length))
                : "无法显示名称",
            kind, openable ? FIRST_ENTRY + i : 0,
            openable ? CUBE_ROW_MARQUEE : CUBE_ROW_INFO);
  }
  if (!streaming && has_next)
    ui->row(ui->parent, "下一页", NULL, NEXT, 0);
  if (ui->size >= sizeof(cube_list_navigation_ui_v1)) {
    const cube_list_navigation_ui_v1 *navigation =
        (const cube_list_navigation_ui_v1 *)ui;
    uint32_t depth = current.length != 0;
    for (uint32_t i = 0; i < current.length; ++i)
      depth += current.bytes[i] == '/';
    navigation->list_navigation(ui->owner, depth, depth ? PARENT : 0);
  }
  return 0;
}
static int32_t event(uint32_t page, uint32_t action) {
  if (!host)
    return -1;
  if (page != DIRECTORY_PAGE && action == BACK) {
    navigation = 1;
    notice = NULL;
    delete_pending = 0;
    host->redraw(host->owner);
    return 0;
  }
  if (page == FILE_PAGE && selected_length) {
    uint32_t next = action == VIEW_CONTENTS ? TEXT_PAGE
                    : action == VIEW_IMAGE  ? IMAGE_PAGE
                    : action == VIEW_HEX    ? HEX_PAGE
                    : action == DELETE_FILE ? DELETE_PAGE
                                            : UINT32_MAX;
    if (next == UINT32_MAX)
      return -1;
    int32_t result = host->open_page(host->owner, next);
    if (!result) {
      preview_page = 0;
      preview_next = 0;
      notice = NULL;
      delete_pending = 0;
    }
    return result;
  }
  if ((page == TEXT_PAGE || page == HEX_PAGE) &&
      (action == PREVIEW_PREVIOUS || action == PREVIEW_NEXT)) {
    if (action == PREVIEW_PREVIOUS) {
      if (!preview_page)
        return -1;
      --preview_page;
    } else {
      if (!preview_next)
        return -1;
      ++preview_page;
    }
    host->redraw(host->owner);
    return 0;
  }
  if (page == DELETE_PAGE && selected_length && action == CONFIRM_DELETE &&
      !delete_pending) {
    delete_pending = 1;
    host->redraw(host->owner);
    return 0;
  }
  if (page != DIRECTORY_PAGE || pending)
    return -1;
  queue_current(0);
  switch (action) {
  case REFRESH:
    requested.offset = current.offset;
    fall_back_to_first_page = 1;
    break;
  case PARENT:
    while (requested.length) {
      if (requested.bytes[--requested.length] == '/')
        break;
    }
    requested.offset = parent_offsets[requested.length];
    fall_back_to_first_page = 1;
    break;
  case ROOT:
    requested.length = 0;
    break;
  case PREVIOUS:
    if (current.offset < ROWS)
      return -1;
    edge = PREVIOUS;
    requested.offset = current.offset - ROWS;
    break;
  case NEXT:
    if (!has_next || current.offset > UINT32_MAX - ROWS)
      return -1;
    edge = NEXT;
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
    .page_count = 6 | CUBE_PLUGIN_DIRECTORY,
    .activate = activate,
    .deactivate = deactivate,
    .title = title,
    .render = render,
    .event = event,
};
