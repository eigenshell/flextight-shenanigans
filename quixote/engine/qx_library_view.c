/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_library_view.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_paper.h"
#include "ft_pm.h"
#include "ft_text.h"
#include "qx_frame_label.h"
#include "qx_json.h"
#include "qx_out.h"

#define ELLIPSIS "\xe2\x80\xa6"
#define MIDDLE_DOT "\xc2\xb7"
#define LEFT_QUOTE "\xe2\x80\x9c"
#define RIGHT_QUOTE "\xe2\x80\x9d"

#define ASK_AGAIN_AFTER_RESTART                                           \
  "remembered: the browser asks once more after a restart: Allow access " \
  "(Chrome: " LEFT_QUOTE "Allow on every visit" RIGHT_QUOTE               \
  " keeps it allowed)"

typedef struct heap_text {
  char* bytes;
  size_t length;
  size_t capacity;
  bool ran_out_of_memory;
} heap_text;

static bool grow_room_for(heap_text* text, size_t more_bytes) {
  if(text->ran_out_of_memory) return false;
  qx_out grown = {(uint8_t*)text->bytes, text->length, text->capacity};
  if(qx_out_reserve_more(&grown, more_bytes, NULL) != 0) {
    text->ran_out_of_memory = true;
    return false;
  }
  text->bytes = (char*)grown.bytes;
  text->capacity = grown.capacity;
  return true;
}

static void grow_bytes(heap_text* text, const char* bytes, size_t count) {
  if(grow_room_for(text, count) == false) return;
  if(count > 0) memcpy(text->bytes + text->length, bytes, count);
  text->length += count;
  text->bytes[text->length] = '\0';
}

static void grow_text(heap_text* text, const char* words) {
  grow_bytes(text, words, strlen(words));
}

static void grow_json(heap_text* text, const qx_json* value) {
  ft_text_buffer count = {NULL, 0, 0};
  qx_json_write(value, &count);
  if(grow_room_for(text, count.length) == false) return;
  ft_text_buffer fill = {text->bytes + text->length, count.length + 1, 0};
  qx_json_write(value, &fill);
  text->length += count.length;
}

static void grow_json_string(heap_text* text, const char* bytes,
                             size_t byte_count) {
  ft_text_buffer counting_pass = {NULL, 0, 0};
  qx_json_write_string_bytes(bytes, byte_count, &counting_pass);
  if(grow_room_for(text, counting_pass.length) == false) return;
  ft_text_buffer filling_pass = {text->bytes + text->length,
                                 counting_pass.length + 1, 0};
  qx_json_write_string_bytes(bytes, byte_count, &filling_pass);
  text->length += counting_pass.length;
}

static void grow_text_then_json_text(heap_text* text, const char* before,
                                     const heap_text* words) {
  grow_text(text, before);
  grow_json_string(text, words->bytes, words->length);
}

static void grow_text_then_bool(heap_text* text, const char* before,
                                bool is_true) {
  grow_text(text, before);
  grow_text(text, is_true ? "true" : "false");
}

static void grow_json_or_null(heap_text* text, const qx_json* value_or_null) {
  if(value_or_null != NULL) {
    grow_json(text, value_or_null);
  } else {
    grow_text(text, "null");
  }
}

static void free_helper_text(heap_text* text, heap_text* helper) {
  if(helper->ran_out_of_memory) text->ran_out_of_memory = true;
  free(helper->bytes);
}

static void grow_json_number(heap_text* text, double number) {
  qx_json node;
  memset(&node, 0, sizeof node);
  node.type = QX_JSON_NUMBER;
  node.number = number;
  grow_json(text, &node);
}

static char* grow_take(heap_text* text, ft_err* error) {
  if(text->ran_out_of_memory == false && text->bytes == NULL)
    grow_bytes(text, "", 0);
  if(text->ran_out_of_memory) {
    free(text->bytes);
    ft_fail(error, "out of memory");
    return NULL;
  }
  return text->bytes;
}

static void grow_js_string_of_number(heap_text* text, double number) {
  char words[QX_JSON_JS_NUMBER_TEXT_BYTES];
  ft_text_buffer buffer = {words, sizeof words, 0};
  qx_json_write_js_number(number, &buffer);
  grow_text(text, words);
}

static void grow_js_string_of(heap_text* text,
                              const qx_json* value_or_undefined) {
  const qx_json* value = value_or_undefined;
  if(value == NULL) {
    grow_text(text, "undefined");
    return;
  }
  switch(value->type) {
    case QX_JSON_NULL:
      grow_text(text, "null");
      return;
    case QX_JSON_BOOL:
      grow_text(text, value->is_true ? "true" : "false");
      return;
    case QX_JSON_NUMBER:
      grow_js_string_of_number(text, value->number);
      return;
    case QX_JSON_STRING:
      grow_bytes(text, value->string, value->string_length);
      return;
    case QX_JSON_ARRAY:
      for(const qx_json* m = value->first; m != NULL; m = m->next) {
        if(m->type != QX_JSON_NULL) grow_js_string_of(text, m);
        if(m->next != NULL) grow_text(text, ",");
      }
      return;
    case QX_JSON_OBJECT:
      grow_text(text, "[object Object]");
      return;
  }
}

static bool is_js_strictly_equal(const qx_json* a, const qx_json* b) {
  if(a == NULL || b == NULL) return a == b;
  if(a->type != b->type) return false;
  switch(a->type) {
    case QX_JSON_NULL:
      return true;
    case QX_JSON_BOOL:
      return a->is_true == b->is_true;
    case QX_JSON_NUMBER:
      return a->number == b->number;
    case QX_JSON_STRING:
      return a->string_length == b->string_length &&
             memcmp(a->string, b->string, a->string_length) == 0;
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return a == b;
  }
  return false;
}

static bool is_text(const qx_json* value, const char* words) {
  return qx_json_string_is(value, words);
}

static const qx_json* member(const qx_json* object, const char* key) {
  return qx_json_get(object, key);
}

static qx_json* first_item_or_null(const qx_json* list) {
  return list != NULL && list->type == QX_JSON_ARRAY ? list->first : NULL;
}

static qx_json* find_frame(const qx_json* list, const qx_json* n) {
  for(qx_json* m = first_item_or_null(list); m != NULL; m = m->next) {
    if(is_js_strictly_equal(member(m, "n"), n)) return m;
  }
  return NULL;
}

static void grow_slice_after_ascii_prefix(heap_text* text, const qx_json* value,
                                          size_t ascii_prefix_bytes) {
  if(value == NULL || value->type != QX_JSON_STRING) return;
  if(value->string_length <= ascii_prefix_bytes) return;
  grow_bytes(text, value->string + ascii_prefix_bytes,
             value->string_length - ascii_prefix_bytes);
}

typedef enum library_case {
  LIBRARY_BROWSER_HAS_NO_DIRECTORY_PICKER,
  LIBRARY_NO_FOLDER_CHOSEN,
  LIBRARY_REMEMBERED_ASKS_AGAIN,
  LIBRARY_ACCESS_REFUSED,
  LIBRARY_NOT_OPENED,
  LIBRARY_OPEN,
  LIBRARY_NOT_A_LIBRARY,
  LIBRARY_NEWER_SCHEMA_READ_ONLY,
  LIBRARY_JSON_BROKEN,
  LIBRARY_STATE_UNKNOWN_TO_PAGE
} library_case;

static library_case classify_library(const qx_json* in) {
  const qx_json* state = member(in, "state");
  const qx_json* dir = member(in, "dir");
  if(qx_json_is_js_truthy(member(in, "api")) == false)
    return LIBRARY_BROWSER_HAS_NO_DIRECTORY_PICKER;
  if(dir == NULL || dir->type != QX_JSON_STRING)
    return LIBRARY_NO_FOLDER_CHOSEN;
  if(is_text(member(in, "perm"), "prompt"))
    return LIBRARY_REMEMBERED_ASKS_AGAIN;
  if(is_text(member(in, "perm"), "denied")) return LIBRARY_ACCESS_REFUSED;
  if(qx_json_is_js_truthy(state) == false) return LIBRARY_NOT_OPENED;
  if(is_text(state, "library")) return LIBRARY_OPEN;
  if(is_text(state, "not-a-library")) return LIBRARY_NOT_A_LIBRARY;
  if(is_text(state, "newer")) return LIBRARY_NEWER_SCHEMA_READ_ONLY;
  if(is_text(state, "broken")) return LIBRARY_JSON_BROKEN;
  return LIBRARY_STATE_UNKNOWN_TO_PAGE;
}

static void grow_why_or(heap_text* text, const qx_json* why,
                        const char* otherwise) {
  if(qx_json_is_js_truthy(why)) {
    grow_js_string_of(text, why);
  } else {
    grow_text(text, otherwise);
  }
}

static void write_card_c_words(const qx_json* in, library_case where,
                               heap_text* words, bool* is_error,
                               bool* shows_allow_access,
                               bool* shows_create_library) {
  const qx_json* why = member(in, "why");
  *is_error = false;
  *shows_allow_access = false;
  *shows_create_library = false;
  switch(where) {
    case LIBRARY_BROWSER_HAS_NO_DIRECTORY_PICKER:
      grow_text(words, QX_LIBRARY_VIEW_NO_API);
      *is_error = true;
      break;
    case LIBRARY_NO_FOLDER_CHOSEN:
      grow_why_or(words, why,
                  "no library chosen: Choose" ELLIPSIS
                  " a folder (an empty one becomes a new library)");
      *is_error = qx_json_is_js_truthy(why);
      break;
    case LIBRARY_REMEMBERED_ASKS_AGAIN:
      *shows_allow_access = true;
      grow_text(words, ASK_AGAIN_AFTER_RESTART);
      break;
    case LIBRARY_ACCESS_REFUSED:
      *shows_allow_access = true;
      grow_text(words,
                "the browser refused access: Allow access, or Choose "
                "other location" ELLIPSIS);
      *is_error = true;
      break;
    case LIBRARY_NOT_OPENED:
      grow_why_or(words, why, "not opened");
      *is_error = true;
      break;
    case LIBRARY_OPEN:
      grow_text(words, "library open: read and write allowed");
      break;
    case LIBRARY_NOT_A_LIBRARY:
      *shows_create_library = true;
      grow_text(words, "not a library yet (");
      grow_js_string_of(words, why);
      grow_text(words, "): Create library here makes one");
      break;
    case LIBRARY_NEWER_SCHEMA_READ_ONLY:
      grow_js_string_of(words, why);
      grow_text(words, ": read only, nothing is written (update this page)");
      *is_error = true;
      break;
    case LIBRARY_JSON_BROKEN:
      grow_js_string_of(words, why);
      grow_text(words, ": nothing is written or repaired");
      *is_error = true;
      break;
    case LIBRARY_STATE_UNKNOWN_TO_PAGE:
      break;
  }
}

static bool write_viewer_words_unless_listable(const qx_json* in,
                                               library_case where,
                                               heap_text* words,
                                               bool* is_error) {
  const qx_json* why = member(in, "why");
  const qx_json* dir = member(in, "dir");
  *is_error = true;
  switch(where) {
    case LIBRARY_BROWSER_HAS_NO_DIRECTORY_PICKER:
      grow_text(words, QX_LIBRARY_VIEW_NO_API);
      return true;
    case LIBRARY_NO_FOLDER_CHOSEN:
      grow_why_or(words, why,
                  "no library chosen: choose its folder on the scan screen "
                  "(the Library card)");
      *is_error = qx_json_is_js_truthy(why);
      return true;
    case LIBRARY_REMEMBERED_ASKS_AGAIN:
      grow_js_string_of(words, dir);
      grow_text(words, ": " ASK_AGAIN_AFTER_RESTART);
      *is_error = false;
      return true;
    case LIBRARY_ACCESS_REFUSED:
      grow_js_string_of(words, dir);
      grow_text(words, ": the browser refused access: Allow access");
      return true;
    case LIBRARY_NOT_A_LIBRARY:
      grow_js_string_of(words, dir);
      grow_text(words, " is not a library (");
      grow_js_string_of(words, why);
      grow_text(words, "): the Library card makes one");
      return true;
    case LIBRARY_JSON_BROKEN:
      grow_js_string_of(words, dir);
      grow_text(words, ": ");
      grow_js_string_of(words, why);
      grow_text(words, ": nothing is read or written");
      return true;
    case LIBRARY_NOT_OPENED:
    case LIBRARY_STATE_UNKNOWN_TO_PAGE:
      grow_js_string_of(words, dir);
      grow_text(words, ": ");
      grow_why_or(words, why, "not opened");
      return true;
    case LIBRARY_OPEN:
    case LIBRARY_NEWER_SCHEMA_READ_ONLY:
      return false;
  }
  return false;
}

char* qx_library_view_words(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  library_case where = classify_library(in);
  const qx_json* dir = member(in, "dir");
  bool has_dir = dir != NULL && dir->type == QX_JSON_STRING;
  heap_text card = {NULL, 0, 0, false};
  bool card_bad = false;
  bool allow = false;
  bool make = false;
  write_card_c_words(in, where, &card, &card_bad, &allow, &make);
  const qx_json* last_click_outcome = member(in, "said");
  if(qx_json_is_js_truthy(last_click_outcome)) {
    grow_text(&card, " " MIDDLE_DOT " ");
    grow_js_string_of(&card, last_click_outcome);
  }
  card_bad = card_bad || qx_json_is_js_truthy(member(in, "said_bad"));
  heap_text viewer = {NULL, 0, 0, false};
  bool viewer_bad = false;
  bool has_words =
    write_viewer_words_unless_listable(in, where, &viewer, &viewer_bad);
  bool perm_asks = is_text(member(in, "perm"), "prompt") ||
                   is_text(member(in, "perm"), "denied");

  heap_text out = {NULL, 0, 0, false};
  grow_text(&out, "{\"card\":{\"path\":");
  if(has_dir) {
    grow_json(&out, dir);
  } else {
    grow_text(&out, "\"no folder chosen\"");
  }
  grow_text_then_bool(&out, ",\"path_none\":", has_dir == false);
  grow_text_then_bool(&out, ",\"path_ok\":", where == LIBRARY_OPEN);
  grow_text_then_bool(&out, ",\"pick_hidden\":",
                      where == LIBRARY_BROWSER_HAS_NO_DIRECTORY_PICKER);
  grow_text(&out, ",\"pick_label\":");
  grow_text(&out, has_dir ? "\"Choose other location" ELLIPSIS "\""
                          : "\"Choose" ELLIPSIS "\"");
  grow_text_then_bool(&out, ",\"make_hidden\":", make == false);
  grow_text_then_bool(&out, ",\"allow_hidden\":", allow == false);
  grow_text_then_json_text(&out, ",\"text\":", &card);
  grow_text_then_bool(&out, ",\"bad\":", card_bad);
  grow_text(&out, "},\"viewer\":{\"words\":");
  if(has_words) {
    grow_text_then_json_text(&out, "{\"text\":", &viewer);
    grow_text_then_bool(&out, ",\"bad\":", viewer_bad);
    grow_text(&out, "}");
  } else {
    grow_text(&out, "null");
  }
  grow_text_then_bool(&out, ",\"allow\":", has_dir && perm_asks);
  grow_text(&out, "}}");
  free_helper_text(&out, &card);
  free_helper_text(&out, &viewer);
  qx_json_free(in);
  return grow_take(&out, error);
}

typedef struct listed_file {
  const qx_json* path_from_scan_folder;
  const qx_json* size_bytes_or_null;
  bool is_named_by_scan_json;
} listed_file;

static listed_file* find_file(listed_file* files, size_t count,
                              const qx_json* path) {
  for(size_t i = 0; i < count; i++) {
    if(is_js_strictly_equal(files[i].path_from_scan_folder, path))
      return &files[i];
  }
  return NULL;
}

static bool mark_named_if_listed(listed_file* files, size_t count,
                                 const qx_json* path) {
  listed_file* file = find_file(files, count, path);
  if(file == NULL) return false;
  file->is_named_by_scan_json = true;
  return true;
}

static size_t utf8_sequence_bytes(uint32_t lead_byte, size_t bytes_left) {
  if(lead_byte >= 0xf0 && bytes_left >= 4) return 4;
  if(lead_byte >= 0xe0 && bytes_left >= 3) return 3;
  if(lead_byte >= 0xc0 && bytes_left >= 2) return 2;
  return 1;
}

static uint32_t utf8_lead_byte_bits(uint32_t lead_byte, size_t sequence_bytes) {
  switch(sequence_bytes) {
    case 4:
      return lead_byte & 0x07;
    case 3:
      return lead_byte & 0x0f;
    case 2:
      return lead_byte & 0x1f;
    default:
      return lead_byte;
  }
}

static uint32_t with_utf8_continuation_bits(uint32_t code,
                                            unsigned char continuation_byte) {
  return (code << 6) | (continuation_byte & 0x3f);
}

static uint32_t high_utf16_surrogate_of(uint32_t code_point_past_ffff) {
  return 0xd800 | ((code_point_past_ffff - 0x10000) >> 10);
}

static uint32_t low_utf16_surrogate_of(uint32_t code_point_past_ffff) {
  return 0xdc00 | ((code_point_past_ffff - 0x10000) & 0x3ff);
}

static uint32_t next_utf16_unit(const qx_json* text, size_t* at,
                                uint32_t* pending_low_surrogate_or_0) {
  uint32_t* pending = pending_low_surrogate_or_0;
  if(*pending != 0) {
    uint32_t unit = *pending;
    *pending = 0;
    return unit;
  }
  const unsigned char* bytes = (const unsigned char*)text->string;
  size_t left = text->string_length - *at;
  uint32_t lead = bytes[*at];
  size_t count = utf8_sequence_bytes(lead, left);
  uint32_t code = utf8_lead_byte_bits(lead, count);
  for(size_t i = 1; i < count; i++)
    code = with_utf8_continuation_bits(code, bytes[*at + i]);
  *at += count;
  if(code < 0x10000) return code;
  *pending = low_utf16_surrogate_of(code);
  return high_utf16_surrogate_of(code);
}

static int compare_by_utf16_units(const qx_json* a, const qx_json* b) {
  size_t at_a = 0;
  size_t at_b = 0;
  uint32_t pending_a = 0;
  uint32_t pending_b = 0;
  while(true) {
    bool a_done = at_a >= a->string_length && pending_a == 0;
    bool b_done = at_b >= b->string_length && pending_b == 0;
    if(a_done || b_done) return a_done == b_done ? 0 : (a_done ? -1 : 1);
    uint32_t unit_a = next_utf16_unit(a, &at_a, &pending_a);
    uint32_t unit_b = next_utf16_unit(b, &at_b, &pending_b);
    if(unit_a != unit_b) return unit_a < unit_b ? -1 : 1;
  }
}

static int compare_listed_file_paths_for_qsort(const void* a, const void* b) {
  const listed_file* file_a = *(const listed_file* const*)a;
  const listed_file* file_b = *(const listed_file* const*)b;
  return compare_by_utf16_units(file_a->path_from_scan_folder,
                                file_b->path_from_scan_folder);
}

static size_t digits_at(const char* text, size_t length, size_t at) {
  size_t count = 0;
  while(
    at + count < length && text[at + count] >= '0' && text[at + count] <= '9')
    count++;
  return count;
}

static bool has_ending_at(const char* text, size_t length, size_t at,
                          const char* ending) {
  size_t ending_length = strlen(ending);
  return length - at == ending_length &&
         memcmp(text + at, ending, ending_length) == 0;
}

static bool is_a_scan_log_name(const char* text, size_t length) {
  static const char FIRST[] = "scan.log";
  static const char NUMBERED[] = "scan_";
  if(has_ending_at(text, length, 0, FIRST)) return true;
  size_t start = sizeof NUMBERED - 1;
  if(length <= start || memcmp(text, NUMBERED, start) != 0) return false;
  size_t digits = digits_at(text, length, start);
  return digits > 0 && has_ending_at(text, length, start + digits, ".log");
}

static bool is_a_kept_preview_name(const char* text, size_t length) {
  static const char FOLDER[] = "raw/preview";
  size_t at = sizeof FOLDER - 1;
  if(length <= at || memcmp(text, FOLDER, at) != 0) return false;
  at += digits_at(text, length, at);
  if(at < length && text[at] == '_') {
    size_t digits = digits_at(text, length, at + 1);
    if(digits < 3) return false;
    at += 1 + digits;
  }
  return has_ending_at(text, length, at, ".dng");
}

static bool is_a_known_file_of_the_folder(const qx_json* path) {
  if(path == NULL || path->type != QX_JSON_STRING) return false;
  static const char FOCUS[] = "focus/";
  static const char DNG[] = ".dng";
  const char* text = path->string;
  size_t length = path->string_length;
  if(is_a_scan_log_name(text, length) || is_a_kept_preview_name(text, length))
    return true;
  size_t focus = sizeof FOCUS - 1;
  size_t dng = sizeof DNG - 1;
  return length > focus + dng &&
         memcmp(text, FOCUS, focus) == 0 &&
         memcmp(text + length - dng, DNG, dng) == 0;
}

static void write_look(heap_text* out, const qx_json* scan, listed_file* files,
                       size_t file_count) {
  for(size_t i = 0; i < file_count; i++) {
    if(is_text(files[i].path_from_scan_folder, "scan.json") ||
       is_a_known_file_of_the_folder(files[i].path_from_scan_folder))
      files[i].is_named_by_scan_json = true;
  }
  const char* proxy = "none";
  const qx_json* proxy_path = member(scan, "proxy");
  if(proxy_path != NULL && proxy_path->type != QX_JSON_NULL) {
    proxy =
      mark_named_if_listed(files, file_count, proxy_path) ? "ok" : "missing";
  }
  grow_text(out, "{\"proxy\":\"");
  grow_text(out, proxy);
  grow_text(out, "\",\"frames\":[");
  bool first = true;
  for(const qx_json* f = first_item_or_null(member(scan, "frames")); f != NULL;
      f = f->next) {
    const char* raw = "none";
    const char* rendered = "not rendered";
    const qx_json* raw_record = member(f, "raw");
    if(qx_json_is_js_truthy(raw_record)) {
      const qx_json* raw_path = member(raw_record, "file");
      listed_file* file = find_file(files, file_count, raw_path);
      if(file == NULL) {
        raw = "missing";
      } else {
        file->is_named_by_scan_json = true;
        bool same = is_js_strictly_equal(file->size_bytes_or_null,
                                         member(raw_record, "bytes"));
        raw = same ? "ok" : "size changed";
      }
    }
    const qx_json* out_record = member(f, "out");
    if(qx_json_is_js_truthy(out_record)) {
      bool has_jpeg =
        mark_named_if_listed(files, file_count, member(out_record, "file"));
      bool has_thumb =
        mark_named_if_listed(files, file_count, member(out_record, "thumb"));
      if(has_jpeg && has_thumb) rendered = "rendered";
    }
    for(const qx_json* e = first_item_or_null(member(f, "earlier")); e != NULL;
        e = e->next)
      mark_named_if_listed(files, file_count, e);
    if(first == false) grow_text(out, ",");
    first = false;
    grow_text(out, "{\"n\":");
    grow_json_or_null(out, member(f, "n"));
    grow_text(out, ",\"raw\":\"");
    grow_text(out, raw);
    grow_text(out, "\",\"out\":\"");
    grow_text(out, rendered);
    grow_text(out, "\"}");
  }
  grow_text(out, "],\"unknown\":[");
  const listed_file** unknown = malloc((file_count + 1) * sizeof *unknown);
  if(unknown == NULL) {
    out->ran_out_of_memory = true;
    return;
  }
  size_t unknown_count = 0;
  for(size_t i = 0; i < file_count; i++) {
    if(files[i].is_named_by_scan_json == false)
      unknown[unknown_count++] = &files[i];
  }
  qsort(unknown, unknown_count, sizeof *unknown,
        compare_listed_file_paths_for_qsort);
  for(size_t i = 0; i < unknown_count; i++) {
    if(i > 0) grow_text(out, ",");
    grow_json(out, unknown[i]->path_from_scan_folder);
  }
  free(unknown);
  grow_text(out, "]}");
}

char* qx_library_view_look(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* list = member(in, "files");
  size_t count = list != NULL && list->type == QX_JSON_ARRAY ? list->count : 0;
  listed_file* files = malloc((count + 1) * sizeof *files);
  if(files == NULL) {
    qx_json_free(in);
    ft_fail(error, "out of memory");
    return NULL;
  }
  size_t file_count = 0;
  for(const qx_json* m = first_item_or_null(list); m != NULL; m = m->next) {
    const qx_json* path = first_item_or_null(m);
    if(path == NULL || path->type != QX_JSON_STRING) continue;
    files[file_count].path_from_scan_folder = path;
    files[file_count].size_bytes_or_null = path->next;
    files[file_count].is_named_by_scan_json = false;
    file_count++;
  }
  heap_text out = {NULL, 0, 0, false};
  write_look(&out, member(in, "scan"), files, file_count);
  free(files);
  qx_json_free(in);
  return grow_take(&out, error);
}

typedef enum frame_state {
  FRAME_NOT_SCANNED,
  FRAME_RAW_MISSING,
  FRAME_RAW_CHANGED,
  FRAME_NOT_RENDERED,
  FRAME_RENDERED
} frame_state;

static frame_state classify_frame(const qx_json* frame,
                                  const qx_json* frame_look) {
  if(qx_json_is_js_truthy(member(frame, "raw")) == false)
    return FRAME_NOT_SCANNED;
  if(is_text(member(frame_look, "raw"), "missing")) return FRAME_RAW_MISSING;
  if(is_text(member(frame_look, "raw"), "size changed"))
    return FRAME_RAW_CHANGED;
  if(is_text(member(frame_look, "out"), "rendered") == false)
    return FRAME_NOT_RENDERED;
  return FRAME_RENDERED;
}

static void grow_padded_to_two_digits(heap_text* text, const qx_json* n) {
  heap_text ascii_number = {NULL, 0, 0, false};
  grow_js_string_of(&ascii_number, n);
  if(ascii_number.ran_out_of_memory == false && ascii_number.length < 2)
    grow_text(text, "0");
  if(ascii_number.ran_out_of_memory) text->ran_out_of_memory = true;
  grow_bytes(text, ascii_number.bytes, ascii_number.length);
  free(ascii_number.bytes);
}

static void grow_frame_label(heap_text* text, const qx_json* scan,
                             const qx_json* frame) {
  const qx_json* number = member(frame, "number");
  char letters[QX_JSON_JS_NUMBER_TEXT_BYTES];
  ft_text_buffer label = {letters, sizeof letters, 0};
  if(number != NULL && number->type == QX_JSON_NUMBER) {
    grow_padded_to_two_digits(text, number);
    return;
  }
  qx_frame_label_write_of_frame(scan, frame, &label);
  grow_text(text, letters);
}

static const qx_json* frame_ppi_or_strip_ppi(const qx_json* scan,
                                             const qx_json* frame) {
  const qx_json* ppi = member(frame, "ppi");
  return ppi != NULL && ppi->type == QX_JSON_NUMBER ? ppi : member(scan, "ppi");
}

static void grow_frame_size(heap_text* words, const qx_json* scan,
                            const qx_json* frame) {
  static const double PIXELS_PER_MEGAPIXEL = 1e6;
  const qx_json* raw = member(frame, "raw");
  if(qx_json_is_js_truthy(raw) == false) return;
  const qx_json* ppi = frame_ppi_or_strip_ppi(scan, frame);
  if(ppi == NULL || ppi->type != QX_JSON_NUMBER) return;
  grow_js_string_of(words, ppi);
  grow_text(words, " ppi");
  const qx_json* columns = member(raw, "columns");
  const qx_json* rows = member(raw, "rows");
  if(columns != NULL &&
     rows != NULL &&
     columns->type == QX_JSON_NUMBER &&
     rows->type == QX_JSON_NUMBER) {
    grow_text(words, " " MIDDLE_DOT " ");
    grow_js_string_of(words, columns);
    grow_text(words, " \xc3\x97 ");
    grow_js_string_of(words, rows);
    char megapixels[32];
    snprintf(megapixels, sizeof megapixels, " px (%.1f MP)",
             columns->number * rows->number / PIXELS_PER_MEGAPIXEL);
    grow_text(words, megapixels);
  }
}

static const char* frame_state_words(frame_state state) {
  switch(state) {
    case FRAME_NOT_SCANNED:
      return "not scanned";
    case FRAME_RAW_MISSING:
      return "raw missing";
    case FRAME_RAW_CHANGED:
      return "raw changed";
    case FRAME_NOT_RENDERED:
      return "not developed";
    case FRAME_RENDERED:
      return "developed";
  }
  return "";
}

static bool is_trouble(frame_state state) {
  return state == FRAME_RAW_MISSING || state == FRAME_RAW_CHANGED;
}

static void write_tile(heap_text* out, const qx_json* scan,
                       const qx_json* frame, const qx_json* look, bool can_edit,
                       bool is_brief) {
  const qx_json* out_record = member(frame, "out");
  frame_state classified = classify_frame(frame, look);
  const char* state = frame_state_words(classified);
  heap_text label = {NULL, 0, 0, false};
  grow_frame_label(&label, scan, frame);
  const qx_json* name = member(frame, "name");
  if(qx_json_is_js_truthy(name)) {
    grow_text(&label, " ");
    grow_js_string_of(&label, name);
  }
  grow_text(out, "{\"n\":");
  grow_json_or_null(out, member(frame, "n"));
  grow_text(out, ",\"number\":");
  grow_json_or_null(out, member(frame, "number"));
  grow_text_then_json_text(out, ",\"label\":", &label);
  grow_text(out, ",\"state\":\"");
  grow_text(out, state);
  grow_text(out, "\"");
  if(is_brief) {
    grow_text(out, ",\"trouble\":\"");
    grow_text(out, is_trouble(classified) ? state : "");
    grow_text(out, "\"");
  } else {
    heap_text size = {NULL, 0, 0, false};
    grow_frame_size(&size, scan, frame);
    grow_text_then_json_text(out, ",\"size\":", &size);
    free_helper_text(out, &size);
  }
  bool is_raw_ok = is_text(member(look, "raw"), "ok");
  grow_text_then_bool(out, ",\"edit\":", can_edit && is_raw_ok);
  grow_text(out, ",\"thumb\":");
  bool is_rendered = is_text(member(look, "out"), "rendered");
  grow_json_or_null(out, is_rendered ? member(out_record, "thumb") : NULL);
  grow_text(out, "}");
  free_helper_text(out, &label);
}

static const ft_emulsion* find_emulsion(const qx_json* id) {
  for(uint32_t i = 0; ft_get_emulsion_at(i) != NULL; i++) {
    const ft_emulsion* emulsion = ft_get_emulsion_at(i);
    if(qx_json_string_is(id, emulsion->id)) return emulsion;
  }
  return NULL;
}

static void grow_stock_name(heap_text* text, const qx_json* stock) {
  const ft_emulsion* emulsion = find_emulsion(stock);
  if(emulsion != NULL) {
    grow_text(text, emulsion->display_name);
  } else {
    grow_js_string_of(text, stock);
  }
}

static void replace_first_t_with_space(heap_text* text) {
  for(size_t i = 0; i < text->length; i++) {
    if(text->bytes[i] == 'T') {
      text->bytes[i] = ' ';
      break;
    }
  }
}

static bool is_same_paper(const qx_json* paper, const qx_json* other) {
  bool is_paper = qx_json_is_js_truthy(paper);
  if(is_paper != qx_json_is_js_truthy(other)) return false;
  return is_paper == false || qx_json_string_is(other, paper->string);
}

static void grow_papers_of_the_scanned_frames(heap_text* note,
                                              const qx_json* scan) {
  const qx_json* start_paper = member(scan, "paper");
  const qx_json* paper = NULL;
  bool has_scanned_frame = false;
  for(const qx_json* frame = first_item_or_null(member(scan, "frames"));
      frame != NULL; frame = frame->next) {
    if(qx_json_is_js_truthy(member(frame, "raw")) == false) continue;
    const qx_json* own = member(frame, "paper");
    if(own == NULL) own = start_paper;
    if(has_scanned_frame && is_same_paper(paper, own) == false) {
      grow_text(note, "papers differ per frame");
      return;
    }
    has_scanned_frame = true;
    paper = own;
  }
  if(has_scanned_frame == false) paper = start_paper;
  if(qx_json_is_js_truthy(paper)) {
    grow_text(note, "on ");
    grow_js_string_of(note, paper);
  } else {
    grow_text(note, "no paper");
  }
}

static void scan_note(heap_text* note, const qx_json* look,
                      const qx_json* scan) {
  heap_text created = {NULL, 0, 0, false};
  grow_js_string_of(&created, member(scan, "created"));
  replace_first_t_with_space(&created);
  if(created.ran_out_of_memory) note->ran_out_of_memory = true;
  grow_bytes(note, created.bytes, created.length);
  free(created.bytes);
  grow_text(note, " " MIDDLE_DOT " ");
  grow_stock_name(note, member(scan, "emulsion"));
  grow_text(note, " " MIDDLE_DOT " ");
  grow_papers_of_the_scanned_frames(note, scan);
  if(is_text(member(look, "proxy"), "missing"))
    grow_text(note, " " MIDDLE_DOT " this strip's preview is missing");
}

char* qx_library_view_tiles(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* look = member(in, "look");
  const qx_json* scan = member(look, "scan");
  const qx_json* state = member(look, "state");
  const qx_json* why = member(look, "why");
  heap_text note = {NULL, 0, 0, false};
  heap_text out = {NULL, 0, 0, false};
  if(is_text(state, "ok") == false) {
    bool is_read_only = is_text(state, "read-only");
    grow_text(&note, is_read_only ? "read only: " : "broken: ");
    grow_js_string_of(&note, why);
    grow_text(&note, is_read_only ? ": nothing is developed or written here"
                                  : ": shown as it is, never written over");
    grow_text_then_json_text(&out, "{\"note\":", &note);
    grow_text_then_bool(&out, ",\"bad\":", is_text(state, "broken"));
    grow_text(&out, ",\"tiles\":null,\"unknown\":\"\"}");
  } else {
    bool can_edit = qx_json_is_js_truthy(member(in, "read_only")) == false &&
                    qx_json_is_js_truthy(member(in, "writable"));
    bool is_brief = qx_json_is_js_truthy(member(in, "is_brief"));
    if(is_brief == false) scan_note(&note, look, scan);
    grow_text_then_json_text(&out, "{\"note\":", &note);
    grow_text(&out, ",\"bad\":false,\"tiles\":[");
    bool first = true;
    for(const qx_json* f = first_item_or_null(member(look, "frames"));
        f != NULL; f = f->next) {
      const qx_json* frame = find_frame(member(scan, "frames"), member(f, "n"));
      if(frame == NULL) continue;
      if(is_brief && classify_frame(frame, f) == FRAME_NOT_SCANNED) continue;
      if(first == false) grow_text(&out, ",");
      first = false;
      write_tile(&out, scan, frame, f, can_edit, is_brief);
    }
    grow_text(&out, "],\"unknown\":");
    const qx_json* first_unknown = first_item_or_null(member(look, "unknown"));
    if(first_unknown != NULL) {
      heap_text words = {NULL, 0, 0, false};
      grow_text(&words,
                "files this scan does not name (left as they are, "
                "never used): ");
      for(const qx_json* m = first_unknown; m != NULL; m = m->next) {
        if(m->type != QX_JSON_NULL) grow_js_string_of(&words, m);
        if(m->next != NULL) grow_text(&words, ", ");
      }
      grow_json_string(&out, words.bytes, words.length);
      free_helper_text(&out, &words);
    } else {
      grow_text(&out, "\"\"");
    }
    grow_text(&out, "}");
  }
  free_helper_text(&out, &note);
  qx_json_free(in);
  return grow_take(&out, error);
}

static double number_or_nan(const qx_json* object, const char* key) {
  const qx_json* value = member(object, key);
  if(value == NULL || value->type != QX_JSON_NUMBER) return NAN;
  return value->number;
}

#define NARROWEST_MEDIUM_FORMAT_HOLDER_MM 40
#define SHORTEST_COVER_SHEET_MM 100
#define SMALLEST_DRAWN_FRAME_SIDE_MM 1
#define FARTHEST_DRAWN_FRAME_MM 1000
#define GAP_BETWEEN_EVEN_PLACES_MM 2

typedef struct film_place {
  double along_mm, across_mm, length_mm, width_mm;
} film_place;

static const film_place EVEN_PLACE_35MM = {0, 0, 36, 24};
static const film_place EVEN_PLACE_MEDIUM_FORMAT = {0, 0, 56, 56};

typedef struct cover_strip {
  const qx_json* frames;
  bool has_scanned_frame;
  bool has_positions;
  film_place even_place;
  film_place all_frames;
  ft_job job;
} cover_strip;

static bool is_scanned(const qx_json* frame) {
  return qx_json_is_js_truthy(member(frame, "raw"));
}

static bool is_35mm_holder(const qx_json* scan) {
  const qx_json* type = member(member(scan, "holder"), "type");
  if(type == NULL || type->type != QX_JSON_STRING) return false;
  const ft_holder* holder = ft_find_holder(type->string);
  return holder != NULL && holder->width_mm < NARROWEST_MEDIUM_FORMAT_HOLDER_MM;
}

static bool is_drawable(const ft_job_frame* frame) {
  return fabs(frame->along_start_mm) <= FARTHEST_DRAWN_FRAME_MM &&
         fabs(frame->across_start_mm) <= FARTHEST_DRAWN_FRAME_MM &&
         frame->along_length_mm >= SMALLEST_DRAWN_FRAME_SIDE_MM &&
         frame->along_length_mm <= FARTHEST_DRAWN_FRAME_MM &&
         frame->across_width_mm >= SMALLEST_DRAWN_FRAME_SIDE_MM &&
         frame->across_width_mm <= FARTHEST_DRAWN_FRAME_MM;
}

static bool find_place_in_job(const ft_job* job, const qx_json* frame,
                              film_place* place) {
  for(uint32_t i = 0; i < job->frame_count; i++) {
    const ft_job_frame* planned = &job->frames[i];
    if(planned->number != number_or_nan(frame, "n")) continue;
    if(is_drawable(planned) == false) return false;
    place->along_mm = planned->along_start_mm;
    place->across_mm = planned->across_start_mm;
    place->length_mm = planned->along_length_mm;
    place->width_mm = planned->across_width_mm;
    return true;
  }
  return false;
}

static bool read_positions_of_scanned_frames(cover_strip* strip,
                                             const qx_json* job_text) {
  if(job_text == NULL || job_text->type != QX_JSON_STRING) return false;
  if(ft_parse_job(&strip->job, job_text->string, job_text->string_length,
                  NULL) != 0)
    return false;
  for(const qx_json* f = strip->frames; f != NULL; f = f->next) {
    film_place place;
    if(is_scanned(f) && find_place_in_job(&strip->job, f, &place) == false)
      return false;
  }
  return true;
}

static bool find_place_on_film(const cover_strip* strip, const qx_json* frame,
                               uint32_t index, film_place* place) {
  if(strip->has_positions) return find_place_in_job(&strip->job, frame, place);
  *place = strip->even_place;
  place->along_mm = index * (place->length_mm + GAP_BETWEEN_EVEN_PLACES_MM);
  return true;
}

static film_place place_around_both(film_place a, film_place b) {
  double along_end = fmax(a.along_mm + a.length_mm, b.along_mm + b.length_mm);
  double across_end = fmax(a.across_mm + a.width_mm, b.across_mm + b.width_mm);
  film_place both;
  both.along_mm = fmin(a.along_mm, b.along_mm);
  both.across_mm = fmin(a.across_mm, b.across_mm);
  both.length_mm = along_end - both.along_mm;
  both.width_mm = across_end - both.across_mm;
  return both;
}

static void lay_out_cover_strip(cover_strip* strip, const qx_json* scan) {
  strip->frames = first_item_or_null(member(scan, "frames"));
  strip->has_scanned_frame = false;
  for(const qx_json* f = strip->frames; f != NULL; f = f->next)
    if(is_scanned(f)) strip->has_scanned_frame = true;
  if(strip->has_scanned_frame == false) return;
  strip->even_place =
    is_35mm_holder(scan) ? EVEN_PLACE_35MM : EVEN_PLACE_MEDIUM_FORMAT;
  strip->has_positions =
    read_positions_of_scanned_frames(strip, member(scan, "job")) ||
    read_positions_of_scanned_frames(strip, member(scan, "detected"));
  bool is_first = true;
  uint32_t index = 0;
  for(const qx_json* f = strip->frames; f != NULL; f = f->next, index++) {
    film_place place;
    if(find_place_on_film(strip, f, index, &place) == false) continue;
    strip->all_frames =
      is_first ? place : place_around_both(strip->all_frames, place);
    is_first = false;
  }
}

static film_place place_before_turning_back(film_place place,
                                            bool is_quarter_turn) {
  if(is_quarter_turn == false) return place;
  film_place before;
  before.length_mm = place.width_mm;
  before.width_mm = place.length_mm;
  before.along_mm = place.along_mm + (place.length_mm - before.length_mm) / 2;
  before.across_mm = place.across_mm + (place.width_mm - before.width_mm) / 2;
  return before;
}

static void write_cover_frame(heap_text* out, const cover_strip* strip,
                              const qx_json* frame, uint32_t index) {
  film_place place;
  if(find_place_on_film(strip, frame, index, &place) == false) return;
  const qx_json* made = member(frame, "out");
  double made_turned = number_or_nan(made, "rotate");
  bool is_quarter_turn = made_turned == 90 || made_turned == 270;
  int32_t turned_degrees =
    is_quarter_turn || made_turned == 180 ? (int32_t)made_turned : 0;
  const film_place* all = &strip->all_frames;
  place = place_before_turning_back(place, is_quarter_turn);
  grow_text(out, "{\"n\":");
  grow_json_or_null(out, member(frame, "n"));
  grow_text(out, ",\"thumb\":");
  grow_json_or_null(out, member(made, "thumb"));
  char box[192];
  snprintf(box, sizeof box,
           ",\"turn_back\":%d,\"left\":%.2f,\"top\":%.2f,"
           "\"width\":%.2f,\"height\":%.2f}",
           (int)-turned_degrees,
           (place.along_mm - all->along_mm) / all->length_mm * 100,
           (place.across_mm - all->across_mm) / all->width_mm * 100,
           place.length_mm / all->length_mm * 100,
           place.width_mm / all->width_mm * 100);
  grow_text(out, box);
}

static void write_cover_strip(heap_text* out, const cover_strip* strip,
                              double sheet_length_mm) {
  char start[96];
  snprintf(start, sizeof start,
           "{\"width\":%.2f,\"width_per_height\":%.4f,\"frames\":[",
           strip->all_frames.length_mm / sheet_length_mm * 100,
           strip->all_frames.length_mm / strip->all_frames.width_mm);
  grow_text(out, start);
  bool is_first = true;
  uint32_t index = 0;
  for(const qx_json* f = strip->frames; f != NULL; f = f->next, index++) {
    if(is_scanned(f) == false) continue;
    if(is_first == false) grow_text(out, ",");
    is_first = false;
    write_cover_frame(out, strip, f, index);
  }
  grow_text(out, "]}");
}

static double length_of_longest_strip_mm(const qx_json* previews) {
  double longest_mm = SHORTEST_COVER_SHEET_MM;
  for(const qx_json* p = first_item_or_null(previews); p != NULL; p = p->next) {
    cover_strip strip;
    if(is_text(member(p, "state"), "ok") == false) continue;
    lay_out_cover_strip(&strip, member(p, "scan"));
    if(strip.has_scanned_frame)
      longest_mm = fmax(longest_mm, strip.all_frames.length_mm);
  }
  return longest_mm;
}

static const char* words_of_a_cover_without_frames(const qx_json* previews) {
  bool has_unreadable = first_item_or_null(previews) == NULL;
  bool has_newer = false;
  for(const qx_json* p = first_item_or_null(previews); p != NULL; p = p->next) {
    const qx_json* state = member(p, "state");
    if(is_text(state, "read-only")) {
      has_newer = true;
    } else if(is_text(state, "ok") == false) {
      has_unreadable = true;
    }
  }
  if(has_unreadable) return "cannot be read";
  return has_newer ? "made by a newer version" : "nothing scanned";
}

char* qx_library_view_cover(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* previews = member(in, "previews");
  double sheet_length_mm = length_of_longest_strip_mm(previews);
  heap_text strips = {NULL, 0, 0, false};
  bool has_strip = false;
  for(const qx_json* p = first_item_or_null(previews); p != NULL; p = p->next) {
    if(is_text(member(p, "state"), "ok") == false) continue;
    cover_strip strip;
    lay_out_cover_strip(&strip, member(p, "scan"));
    if(strip.has_scanned_frame == false) continue;
    if(has_strip) grow_text(&strips, ",");
    has_strip = true;
    write_cover_strip(&strips, &strip, sheet_length_mm);
  }
  heap_text out = {NULL, 0, 0, false};
  grow_text(&out, "{\"words\":\"");
  if(has_strip == false)
    grow_text(&out, words_of_a_cover_without_frames(previews));
  grow_text(&out, "\",\"strips\":[");
  grow_bytes(&out, strips.bytes, strips.length);
  grow_text(&out, "]}");
  free_helper_text(&out, &strips);
  qx_json_free(in);
  return grow_take(&out, error);
}

static void write_why_frame_cannot_open(heap_text* why, const qx_json* read,
                                        const qx_json* n, const qx_json* size,
                                        const qx_json** found_frame) {
  const qx_json* scan = member(read, "scan");
  *found_frame = NULL;
  if(is_text(member(read, "state"), "ok") == false) {
    grow_text(why, "scan.json ");
    grow_js_string_of(why, member(read, "state"));
    grow_text(why, ": ");
    grow_js_string_of(why, member(read, "why"));
    return;
  }
  const qx_json* f = find_frame(member(scan, "frames"), n);
  if(f == NULL || qx_json_is_js_truthy(member(f, "raw")) == false) {
    grow_text(why, "the frame has no raw in scan.json");
    return;
  }
  const qx_json* raw = member(f, "raw");
  const qx_json* raw_file = member(raw, "file");
  if(member(raw, "bytes") == NULL ||
     raw_file == NULL ||
     raw_file->type != QX_JSON_STRING) {
    grow_text(why, "n/a");
    return;
  }
  *found_frame = f;
  if(size == NULL || size->type == QX_JSON_NULL) return;
  if(is_js_strictly_equal(size, member(raw, "bytes"))) return;
  grow_js_string_of(why, member(raw, "file"));
  grow_text(why, " is ");
  grow_js_string_of(why, size);
  grow_text(why, " bytes, scan.json recorded ");
  grow_js_string_of(why, member(raw, "bytes"));
  grow_text(why, ": it changed since the scan");
}

static bool is_heap_text(const qx_json* value, const heap_text* text) {
  return value != NULL &&
         value->type == QX_JSON_STRING &&
         value->string_length == text->length &&
         memcmp(value->string, text->bytes, text->length) == 0;
}

static bool is_jpeg_path_kept_or_in_the_folder(
  const heap_text* path, const qx_json* frame,
  const qx_json* out_folder_names) {
  static const size_t OUT_FOLDER_PREFIX_BYTES = sizeof "out/" - 1;
  for(const qx_json* e = first_item_or_null(member(frame, "earlier"));
      e != NULL; e = e->next)
    if(is_heap_text(e, path)) return true;
  heap_text name = {path->bytes + OUT_FOLDER_PREFIX_BYTES,
                    path->length - OUT_FOLDER_PREFIX_BYTES, 0, false};
  for(const qx_json* listed = first_item_or_null(out_folder_names);
      listed != NULL; listed = listed->next)
    if(is_heap_text(listed, &name)) return true;
  return false;
}

static void grow_first_free_jpeg_path(heap_text* jpg, const heap_text* base,
                                      const qx_json* frame,
                                      const qx_json* out_folder_names) {
  static const int FIRST_RENDER_NUMBER_AFTER_THE_PLAIN_NAME = 2;
  for(int number = FIRST_RENDER_NUMBER_AFTER_THE_PLAIN_NAME - 1;; number++) {
    jpg->length = 0;
    grow_text(jpg, "out/");
    grow_bytes(jpg, base->bytes, base->length);
    if(number >= FIRST_RENDER_NUMBER_AFTER_THE_PLAIN_NAME) {
      char suffix[24];
      snprintf(suffix, sizeof suffix, "-%d", number);
      grow_text(jpg, suffix);
    }
    grow_text(jpg, ".jpg");
    if(jpg->ran_out_of_memory || is_jpeg_path_kept_or_in_the_folder(
                                   jpg, frame, out_folder_names) == false)
      return;
  }
}

char* qx_library_view_frame(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* read = member(in, "read");
  const qx_json* frame = NULL;
  heap_text why = {NULL, 0, 0, false};
  write_why_frame_cannot_open(&why, read, member(in, "n"), member(in, "size"),
                              &frame);
  heap_text out = {NULL, 0, 0, false};
  grow_text_then_json_text(&out, "{\"why\":", &why);
  if(why.length == 0 && frame != NULL) {
    const qx_json* raw = member(frame, "raw");
    const qx_json* out_record = member(frame, "out");
    const qx_json* raw_path = member(raw, "file");
    heap_text base = {NULL, 0, 0, false};
    grow_slice_after_ascii_prefix(&base, raw_path, sizeof "raw/" - 1);
    static const char DNG[] = ".dng";
    size_t dng_length = sizeof DNG - 1;
    if(base.length >= dng_length &&
       memcmp(base.bytes + base.length - dng_length, DNG, dng_length) == 0) {
      base.length -= dng_length;
      base.bytes[base.length] = '\0';
    }
    heap_text jpg = {NULL, 0, 0, false};
    heap_text thumb = {NULL, 0, 0, false};
    grow_first_free_jpeg_path(&jpg, &base, frame, member(in, "names"));
    if(qx_json_is_js_truthy(out_record)) {
      grow_js_string_of(&thumb, member(out_record, "thumb"));
    } else {
      grow_text(&thumb, "out/thumbs/");
      grow_bytes(&thumb, base.bytes, base.length);
      grow_text(&thumb, ".jpg");
    }
    grow_text(&out, ",\"raw\":");
    grow_json(&out, raw_path);
    grow_text(&out, ",\"bytes\":");
    grow_json(&out, member(raw, "bytes"));
    grow_text_then_json_text(&out, ",\"jpg_path\":", &jpg);
    grow_text_then_json_text(&out, ",\"thumb_path\":", &thumb);
    size_t jpg_from = sizeof "out/" - 1;
    size_t thumb_from = sizeof "out/thumbs/" - 1;
    grow_text(&out, ",\"jpg_name\":");
    grow_json_string(&out, jpg.length > jpg_from ? jpg.bytes + jpg_from : "",
                     jpg.length > jpg_from ? jpg.length - jpg_from : 0);
    grow_text(&out, ",\"thumb_name\":");
    grow_json_string(&out,
                     thumb.length > thumb_from ? thumb.bytes + thumb_from : "",
                     thumb.length > thumb_from ? thumb.length - thumb_from : 0);
    free_helper_text(&out, &base);
    free_helper_text(&out, &jpg);
    free_helper_text(&out, &thumb);
  }
  grow_text(&out, "}");
  free_helper_text(&out, &why);
  qx_json_free(in);
  return grow_take(&out, error);
}

static void write_select_option(heap_text* out, const char* id,
                                const char* name, bool is_selected) {
  grow_text(out, "{\"id\":");
  grow_json_string(out, id, strlen(id));
  grow_text(out, ",\"name\":");
  grow_json_string(out, name, strlen(name));
  grow_text_then_bool(out, ",\"selected\":", is_selected);
  grow_text(out, "}");
}

char* qx_library_view_editor(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* scan_emulsion = member(in, "emulsion");
  const qx_json* frame_paper = member(in, "paper");
  const qx_json* frame = member(in, "frame");
  heap_text out = {NULL, 0, 0, false};
  const char* state =
    qx_json_is_js_truthy(member(frame, "out")) ? "developed" : "not developed";
  grow_text(&out, "{\"state\":\"");
  grow_text(&out, state);
  grow_text(&out, "\",\"films\":[");
  const ft_emulsion* own = find_emulsion(scan_emulsion);
  bool first = true;
  for(uint32_t i = 0; own != NULL && ft_get_emulsion_at(i) != NULL; i++) {
    const ft_emulsion* emulsion = ft_get_emulsion_at(i);
    if(emulsion->mode != own->mode) continue;
    if(first == false) grow_text(&out, ",");
    first = false;
    write_select_option(&out, emulsion->id, emulsion->display_name,
                        qx_json_string_is(scan_emulsion, emulsion->id));
  }
  bool takes_papers_through_finish =
    own != NULL && own->print == &ft_print_module_finish;
  grow_text(&out, "],\"own\":");
  grow_text(&out, takes_papers_through_finish ? "\"No paper\""
                                              : "\"No papers for this film\"");
  bool is_own_print = qx_json_is_js_truthy(frame_paper) == false;
  grow_text_then_bool(&out, ",\"own_selected\":", is_own_print);
  grow_text(&out, ",\"papers\":[");
  first = true;
  for(uint32_t i = 0; takes_papers_through_finish && ft_get_paper_at(i) != NULL;
      i++) {
    const ft_paper* paper = ft_get_paper_at(i);
    if((paper->film_mode_bits & FT_PAPER_FILM_MODE_BIT(own->mode)) == 0)
      continue;
    if(first == false) grow_text(&out, ",");
    first = false;
    write_select_option(&out, paper->id, paper->display_name,
                        qx_json_string_is(frame_paper, paper->id));
  }
  grow_text(&out, "]}");
  qx_json_free(in);
  return grow_take(&out, error);
}

static double js_min(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  return a < b ? a : b;
}

static double js_max(double a, double b) {
  if(isnan(a) || isnan(b)) return NAN;
  return a > b ? a : b;
}

static double js_round(double number) {
  double down = floor(number);
  return number - down >= 0.5 ? down + 1 : down;
}

#define BED_MARGIN_CSS_PX 8
#define BEFORE_AFTER_CAPTION_CSS_PX 20
#define SMALLEST_PRINT_LONG_SIDE_PX 16

char* qx_library_view_fit(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  bool compare = qx_json_is_js_truthy(member(in, "compare"));
  double bed_width = number_or_nan(in, "bed_width");
  double bed_height = number_or_nan(in, "bed_height");
  double dpr = number_or_nan(in, "dpr");
  bool dng_rows_transposed_swap_sides =
    fmod(number_or_nan(in, "rotate"), 180) == 0;
  double look_width = dng_rows_transposed_swap_sides
                        ? number_or_nan(in, "height")
                        : number_or_nan(in, "width");
  double look_height = dng_rows_transposed_swap_sides
                         ? number_or_nan(in, "width")
                         : number_or_nan(in, "height");
  double caption = compare ? BEFORE_AFTER_CAPTION_CSS_PX : 0;
  double width = ((compare ? (bed_width - BED_MARGIN_CSS_PX) / 2 : bed_width) -
                  BED_MARGIN_CSS_PX) *
                 dpr;
  double height = (bed_height - BED_MARGIN_CSS_PX - caption) * dpr;
  double scale = js_min(width / look_width, height / look_height);
  double edge = 0;
  if(scale > 0) {
    edge = js_max(SMALLEST_PRINT_LONG_SIDE_PX,
                  js_round(js_max(look_width, look_height) * js_min(scale, 1)));
  }
  heap_text out = {NULL, 0, 0, false};
  grow_text(&out, "{\"width\":");
  grow_json_number(&out, width);
  grow_text(&out, ",\"height\":");
  grow_json_number(&out, height);
  grow_text(&out, ",\"edge\":");
  grow_json_number(&out, edge);
  grow_text(&out, "}");
  qx_json_free(in);
  return grow_take(&out, error);
}

#define FIRST_SIDE_SWAPPING_EXIF_ORIENTATION 5

char* qx_library_view_canvas(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  double width = number_or_nan(in, "width");
  double height = number_or_nan(in, "height");
  double dpr = number_or_nan(in, "dpr");
  const qx_json* prints = member(in, "prints");
  heap_text out = {NULL, 0, 0, false};
  grow_text(&out, "[");
  for(const qx_json* d = first_item_or_null(prints); d != NULL; d = d->next) {
    bool sideways =
      number_or_nan(d, "orientation") >= FIRST_SIDE_SWAPPING_EXIF_ORIENTATION;
    double canvas_width =
      sideways ? number_or_nan(d, "h") : number_or_nan(d, "w");
    double canvas_height =
      sideways ? number_or_nan(d, "w") : number_or_nan(d, "h");
    double scale = js_min(width / canvas_width, height / canvas_height) / dpr;
    grow_text(&out, d == prints->first ? "{\"width\":" : ",{\"width\":");
    grow_json_number(&out, canvas_width);
    grow_text(&out, ",\"height\":");
    grow_json_number(&out, canvas_height);
    grow_text(&out, ",\"css_width\":");
    grow_json_number(&out, canvas_width * scale);
    grow_text(&out, ",\"css_height\":");
    grow_json_number(&out, canvas_height * scale);
    grow_text(&out, "}");
  }
  grow_text(&out, "]");
  qx_json_free(in);
  return grow_take(&out, error);
}

static int set_copy_or_drop_undefined(qx_json* object, const char* key,
                                      const qx_json* value_or_undefined) {
  const qx_json* value = value_or_undefined;
  if(value == NULL) {
    qx_json_remove(object, key);
    return 0;
  }
  qx_json* copy = qx_json_new_copy(value);
  if(copy == NULL) return -1;
  return qx_json_set(object, key, copy);
}

static int drop_paper_the_film_cannot_print(qx_json* object,
                                            const ft_emulsion* emulsion) {
  const qx_json* id = qx_json_get(object, "paper");
  if(id == NULL || id->type != QX_JSON_STRING || id->string_length == 0)
    return 0;
  const ft_paper* paper = ft_find_paper(id->string);
  if(paper != NULL && ft_check_paper(paper, emulsion, NULL) == 0) return 0;
  return qx_json_set(object, "paper", qx_json_parse("\"\"", 2, NULL));
}

static int drop_papers_the_film_cannot_print(qx_json* scan) {
  const ft_emulsion* emulsion = find_emulsion(member(scan, "emulsion"));
  if(emulsion == NULL) return 0;
  if(drop_paper_the_film_cannot_print(scan, emulsion) != 0) return -1;
  qx_json* frames = qx_json_get(scan, "frames");
  for(qx_json* frame = frames->first; frame != NULL; frame = frame->next) {
    if(qx_json_is_object(frame) &&
       drop_paper_the_film_cannot_print(frame, emulsion) != 0)
      return -1;
  }
  return 0;
}

static int merge_choices(qx_json* scan, qx_json* frame, const qx_json* want) {
  const qx_json* kept_film = member(scan, "emulsion");
  const qx_json* wanted_film = member(want, "emulsion");
  bool is_same_film = kept_film != NULL &&
                      kept_film->type == QX_JSON_STRING &&
                      qx_json_string_is(wanted_film, kept_film->string);
  if(set_copy_or_drop_undefined(scan, "emulsion", member(want, "emulsion")) !=
       0 ||
     set_copy_or_drop_undefined(frame, "paper", member(want, "paper")) != 0 ||
     set_copy_or_drop_undefined(frame, "cmyd", member(want, "cmyd")) != 0 ||
     set_copy_or_drop_undefined(frame, "tone", member(want, "tone")) != 0 ||
     set_copy_or_drop_undefined(frame, "rotate", member(want, "rotate")) != 0 ||
     set_copy_or_drop_undefined(frame, "dust", member(want, "dust")) != 0)
    return -1;
  if(is_same_film == false && drop_papers_the_film_cannot_print(scan) != 0)
    return -1;
  qx_json* detail = qx_json_get(frame, "detail");
  qx_json* merged = qx_json_is_object(detail) ? qx_json_new_copy(detail) : NULL;
  if(merged == NULL) {
    ft_err error;
    merged = qx_json_parse("{}", 2, &error);
    if(merged == NULL) return -1;
  }
  const qx_json* wanted = member(want, "detail");
  for(const qx_json* m = qx_json_is_object(wanted) ? wanted->first : NULL;
      m != NULL; m = m->next) {
    if(set_copy_or_drop_undefined(merged, m->key, m) != 0) {
      qx_json_free(merged);
      return -1;
    }
  }
  return qx_json_set(frame, "detail", merged);
}

char* qx_library_view_merge(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  qx_json* read = qx_json_get(in, "read");
  const qx_json* want = member(in, "want");
  qx_json* scan = qx_json_is_object(read) ? qx_json_get(read, "scan") : NULL;
  heap_text why = {NULL, 0, 0, false};
  heap_text out = {NULL, 0, 0, false};
  qx_json* frame = NULL;
  if(is_text(member(read, "state"), "ok") == false) {
    grow_text(&why, "scan.json ");
    grow_js_string_of(&why, member(read, "state"));
    grow_text(&why, ": ");
    grow_js_string_of(&why, member(read, "why"));
  } else {
    frame = find_frame(member(scan, "frames"), member(want, "n"));
    if(frame == NULL || qx_json_is_object(frame) == false) {
      frame = NULL;
      grow_text(&why, "the frame is no longer in scan.json");
    }
  }
  if(frame != NULL && merge_choices(scan, frame, want) != 0)
    out.ran_out_of_memory = true;
  grow_text_then_json_text(&out, "{\"why\":", &why);
  grow_text(&out, ",\"scan\":");
  grow_json_or_null(&out, frame != NULL ? scan : NULL);
  grow_text(&out, "}");
  free_helper_text(&out, &why);
  qx_json_free(in);
  return grow_take(&out, error);
}

static bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }

static bool read_day_number(const qx_json* name, const qx_json* date,
                            double* number) {
  static const char DATE_PATTERN_9_IS_A_DIGIT[] = "9999-99-99";
  size_t date_length = sizeof DATE_PATTERN_9_IS_A_DIGIT - 1;
  if(name->type != QX_JSON_STRING) return false;
  const char* text = name->string;
  size_t length = name->string_length;
  if(length < date_length + 1 + 3) return false;
  for(size_t i = 0; i < date_length; i++) {
    bool fits = DATE_PATTERN_9_IS_A_DIGIT[i] == '9'
                  ? is_ascii_digit(text[i])
                  : text[i] == DATE_PATTERN_9_IS_A_DIGIT[i];
    if(fits == false) return false;
  }
  if(text[date_length] != '_') return false;
  for(size_t i = date_length + 1; i < length; i++) {
    if(is_ascii_digit(text[i]) == false) return false;
  }
  if(date == NULL || date->type != QX_JSON_STRING) return false;
  if(date->string_length != date_length) return false;
  if(memcmp(date->string, text, date_length) != 0) return false;
  size_t digit_count = length - date_length - 1;
  char* digits = malloc(digit_count + 1);
  if(digits == NULL) return false;
  memcpy(digits, text + date_length + 1, digit_count);
  digits[digit_count] = '\0';
  *number = strtod(digits, NULL);
  free(digits);
  return true;
}

char* qx_library_view_name(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* date = member(in, "date");
  double top = 0;
  for(const qx_json* m = first_item_or_null(member(in, "names")); m != NULL;
      m = m->next) {
    double number = 0;
    if(read_day_number(m, date, &number)) top = js_max(top, number);
  }
  heap_text number = {NULL, 0, 0, false};
  grow_js_string_of_number(&number, top + 1);
  heap_text id = {NULL, 0, 0, false};
  grow_js_string_of(&id, date);
  grow_text(&id, "_");
  for(size_t i = number.length; i < 3; i++) grow_text(&id, "0");
  grow_bytes(&id, number.bytes, number.length);
  heap_text out = {NULL, 0, 0, false};
  grow_json_string(&out, id.bytes, id.length);
  free_helper_text(&out, &number);
  free_helper_text(&out, &id);
  qx_json_free(in);
  return grow_take(&out, error);
}
