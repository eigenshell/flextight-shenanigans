/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_library_view.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "ft_pm.h"
#include "ft_text.h"
#include "qx_json.h"

#define ELLIPSIS "\xe2\x80\xa6"
#define MIDDLE_DOT "\xc2\xb7"
#define LEFT_QUOTE "\xe2\x80\x9c"
#define RIGHT_QUOTE "\xe2\x80\x9d"

#define ASK_AGAIN_AFTER_RESTART                                           \
  "remembered: the browser asks once more after a restart: Allow access " \
  "(Chrome: " LEFT_QUOTE "Allow on every visit" RIGHT_QUOTE               \
  " keeps it allowed)"

#define DOUBLE_ROUND_TRIP_DIGITS 17
#define JS_MOST_DIGITS_BEFORE_POINT 21
#define JS_FEWEST_DIGITS_BEFORE_POINT -6

typedef struct heap_text {
  char* bytes;
  size_t length;
  size_t capacity;
  bool ran_out_of_memory;
} heap_text;

static bool grow_room_for(heap_text* text, size_t more_bytes) {
  if(text->ran_out_of_memory) return false;
  if(text->length + more_bytes + 1 <= text->capacity) return true;
  size_t capacity = text->capacity > 0 ? text->capacity : 256;
  while(capacity < text->length + more_bytes + 1) capacity *= 2;
  char* bytes = realloc(text->bytes, capacity);
  if(bytes == NULL) {
    text->ran_out_of_memory = true;
    return false;
  }
  text->bytes = bytes;
  text->capacity = capacity;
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

static void grow_json_text(heap_text* text, const heap_text* words) {
  grow_json_string(text, words->bytes, words->length);
}

static void grow_json_bool(heap_text* text, bool is_true) {
  grow_text(text, is_true ? "true" : "false");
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

static void write_shortest_round_trip_scientific(char* scientific,
                                                 size_t capacity,
                                                 double number) {
  for(int digits = 1; digits <= DOUBLE_ROUND_TRIP_DIGITS; digits++) {
    ft_text_buffer buffer = {scientific, capacity, 0};
    ft_append_format(&buffer, "%.*e", digits - 1, number);
    if(strtod(scientific, NULL) == number) break;
  }
}

static void grow_js_string_of_number(heap_text* text, double number) {
  if(isnan(number)) {
    grow_text(text, "NaN");
    return;
  }
  if(number == 0) {
    grow_text(text, "0");
    return;
  }
  if(number < 0) {
    grow_text(text, "-");
    number = -number;
  }
  if(isinf(number)) {
    grow_text(text, "Infinity");
    return;
  }
  char scientific[40];
  write_shortest_round_trip_scientific(scientific, sizeof scientific, number);
  char digit_list[DOUBLE_ROUND_TRIP_DIGITS + 1];
  int32_t digit_count = 0;
  const char* at = scientific;
  for(; *at != 'e' && *at != '\0'; at++) {
    if(*at != '.') digit_list[digit_count++] = *at;
  }
  int32_t power_of_ten_of_first_digit =
    *at == 'e' ? (int32_t)strtol(at + 1, NULL, 10) : 0;
  while(digit_count > 1 && digit_list[digit_count - 1] == '0') digit_count--;
  int32_t digits_before_point = power_of_ten_of_first_digit + 1;
  if(digit_count <= digits_before_point &&
     digits_before_point <= JS_MOST_DIGITS_BEFORE_POINT) {
    grow_bytes(text, digit_list, (size_t)digit_count);
    for(int32_t i = digit_count; i < digits_before_point; i++)
      grow_text(text, "0");
  } else if(0 < digits_before_point &&
            digits_before_point <= JS_MOST_DIGITS_BEFORE_POINT) {
    grow_bytes(text, digit_list, (size_t)digits_before_point);
    grow_text(text, ".");
    grow_bytes(text, digit_list + digits_before_point,
               (size_t)(digit_count - digits_before_point));
  } else if(JS_FEWEST_DIGITS_BEFORE_POINT < digits_before_point &&
            digits_before_point <= 0) {
    grow_text(text, "0.");
    for(int32_t i = digits_before_point; i < 0; i++) grow_text(text, "0");
    grow_bytes(text, digit_list, (size_t)digit_count);
  } else {
    grow_bytes(text, digit_list, 1);
    if(digit_count > 1) {
      grow_text(text, ".");
      grow_bytes(text, digit_list + 1, (size_t)(digit_count - 1));
    }
    char power[16];
    ft_text_buffer buffer = {power, sizeof power, 0};
    ft_append_format(&buffer, "e%c%d",
                     power_of_ten_of_first_digit >= 0 ? '+' : '-',
                     abs(power_of_ten_of_first_digit));
    grow_text(text, power);
  }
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

static bool is_js_truthy(const qx_json* value) {
  if(value == NULL) return false;
  switch(value->type) {
    case QX_JSON_NULL:
      return false;
    case QX_JSON_BOOL:
      return value->is_true;
    case QX_JSON_NUMBER:
      return value->number != 0 && isnan(value->number) == false;
    case QX_JSON_STRING:
      return value->string_length > 0;
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return true;
  }
  return false;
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

static bool are_lists_equal_member_by_member(const qx_json* a,
                                             const qx_json* b) {
  if(a == NULL || b == NULL) return false;
  if(a->type != QX_JSON_ARRAY || b->type != QX_JSON_ARRAY) return false;
  if(a->count != b->count) return false;
  for(const qx_json *x = a->first, *y = b->first; x != NULL;
      x = x->next, y = y->next) {
    if(is_js_strictly_equal(x, y) == false) return false;
  }
  return true;
}

static bool is_text(const qx_json* value, const char* words) {
  return qx_json_string_is(value, words);
}

static const qx_json* member(const qx_json* object, const char* key) {
  return qx_json_is_object(object) ? qx_json_get(object, key) : NULL;
}

static qx_json* find_frame(const qx_json* list, const qx_json* n) {
  if(list == NULL || list->type != QX_JSON_ARRAY) return NULL;
  for(qx_json* m = list->first; m != NULL; m = m->next) {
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
  if(is_js_truthy(member(in, "api")) == false)
    return LIBRARY_BROWSER_HAS_NO_DIRECTORY_PICKER;
  if(dir == NULL || dir->type != QX_JSON_STRING)
    return LIBRARY_NO_FOLDER_CHOSEN;
  if(is_text(member(in, "perm"), "prompt"))
    return LIBRARY_REMEMBERED_ASKS_AGAIN;
  if(is_text(member(in, "perm"), "denied")) return LIBRARY_ACCESS_REFUSED;
  if(is_js_truthy(state) == false) return LIBRARY_NOT_OPENED;
  if(is_text(state, "library")) return LIBRARY_OPEN;
  if(is_text(state, "not-a-library")) return LIBRARY_NOT_A_LIBRARY;
  if(is_text(state, "newer")) return LIBRARY_NEWER_SCHEMA_READ_ONLY;
  if(is_text(state, "broken")) return LIBRARY_JSON_BROKEN;
  return LIBRARY_STATE_UNKNOWN_TO_PAGE;
}

static void grow_why_or(heap_text* text, const qx_json* why,
                        const char* otherwise) {
  if(is_js_truthy(why)) {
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
      *is_error = is_js_truthy(why);
      break;
    case LIBRARY_REMEMBERED_ASKS_AGAIN:
      *shows_allow_access = true;
      grow_text(words, ASK_AGAIN_AFTER_RESTART);
      break;
    case LIBRARY_ACCESS_REFUSED:
      *shows_allow_access = true;
      grow_text(words,
                "the browser refused access: Allow access, or Choose "
                "another" ELLIPSIS " folder");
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
                  "(card C)");
      *is_error = is_js_truthy(why);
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
      grow_text(words, "): card C makes one");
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
  if(is_js_truthy(last_click_outcome)) {
    grow_text(&card, " " MIDDLE_DOT " ");
    grow_js_string_of(&card, last_click_outcome);
  }
  card_bad = card_bad || is_js_truthy(member(in, "said_bad"));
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
  grow_text(&out, ",\"path_none\":");
  grow_json_bool(&out, has_dir == false);
  grow_text(&out, ",\"pick_hidden\":");
  grow_json_bool(&out, where == LIBRARY_BROWSER_HAS_NO_DIRECTORY_PICKER);
  grow_text(&out, ",\"pick_label\":");
  grow_text(&out, has_dir ? "\"Choose another" ELLIPSIS "\""
                          : "\"Choose" ELLIPSIS "\"");
  grow_text(&out, ",\"make_hidden\":");
  grow_json_bool(&out, make == false);
  grow_text(&out, ",\"allow_hidden\":");
  grow_json_bool(&out, allow == false);
  grow_text(&out, ",\"text\":");
  grow_json_text(&out, &card);
  grow_text(&out, ",\"bad\":");
  grow_json_bool(&out, card_bad);
  grow_text(&out, "},\"viewer\":{\"words\":");
  if(has_words) {
    grow_text(&out, "{\"text\":");
    grow_json_text(&out, &viewer);
    grow_text(&out, ",\"bad\":");
    grow_json_bool(&out, viewer_bad);
    grow_text(&out, "}");
  } else {
    grow_text(&out, "null");
  }
  grow_text(&out, ",\"allow\":");
  grow_json_bool(&out, has_dir && perm_asks);
  grow_text(&out, "}}");
  free(card.bytes);
  free(viewer.bytes);
  qx_json_free(in);
  if(card.ran_out_of_memory || viewer.ran_out_of_memory)
    out.ran_out_of_memory = true;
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

static void write_look(heap_text* out, const qx_json* scan, listed_file* files,
                       size_t file_count, ft_err* error) {
  (void)error;
  for(size_t i = 0; i < file_count; i++) {
    if(is_text(files[i].path_from_scan_folder, "scan.json"))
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
  const qx_json* frames = member(scan, "frames");
  bool first = true;
  for(const qx_json* f =
        frames != NULL && frames->type == QX_JSON_ARRAY ? frames->first : NULL;
      f != NULL; f = f->next) {
    const char* raw = "none";
    const char* rendered = "not rendered";
    const qx_json* raw_record = member(f, "raw");
    if(is_js_truthy(raw_record)) {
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
    if(is_js_truthy(out_record)) {
      bool has_jpeg =
        mark_named_if_listed(files, file_count, member(out_record, "file"));
      bool has_thumb =
        mark_named_if_listed(files, file_count, member(out_record, "thumb"));
      if(has_jpeg && has_thumb) rendered = "rendered";
    }
    const qx_json* earlier = member(f, "earlier");
    for(const qx_json* e = earlier != NULL && earlier->type == QX_JSON_ARRAY
                             ? earlier->first
                             : NULL;
        e != NULL; e = e->next)
      mark_named_if_listed(files, file_count, e);
    if(first == false) grow_text(out, ",");
    first = false;
    grow_text(out, "{\"n\":");
    const qx_json* n = member(f, "n");
    if(n != NULL) {
      grow_json(out, n);
    } else {
      grow_text(out, "null");
    }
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
  for(const qx_json* m = count > 0 ? list->first : NULL; m != NULL;
      m = m->next) {
    const qx_json* path = m->type == QX_JSON_ARRAY ? m->first : NULL;
    if(path == NULL || path->type != QX_JSON_STRING) continue;
    files[file_count].path_from_scan_folder = path;
    files[file_count].size_bytes_or_null = path->next;
    files[file_count].is_named_by_scan_json = false;
    file_count++;
  }
  heap_text out = {NULL, 0, 0, false};
  write_look(&out, member(in, "scan"), files, file_count, error);
  free(files);
  qx_json_free(in);
  return grow_take(&out, error);
}

static bool is_jpeg_recipe_out_of_date(const qx_json* stock,
                                       const qx_json* look,
                                       const qx_json* frame) {
  const qx_json* out = member(frame, "out");
  const qx_json* out_detail = member(out, "detail");
  const qx_json* detail = member(frame, "detail");
  return is_js_strictly_equal(member(out, "stock"), stock) == false ||
         is_js_strictly_equal(member(out, "look"), look) == false ||
         are_lists_equal_member_by_member(member(out, "cmyd"),
                                          member(frame, "cmyd")) == false ||
         is_js_strictly_equal(member(out, "rotate"), member(frame, "rotate")) ==
           false ||
         is_js_strictly_equal(member(out, "dust"), member(frame, "dust")) ==
           false ||
         is_js_strictly_equal(member(out_detail, "nr_sensor"),
                              member(detail, "nr_sensor")) == false ||
         is_js_strictly_equal(member(out_detail, "nr_chroma"),
                              member(detail, "nr_chroma")) == false;
}

typedef enum frame_state {
  FRAME_NOT_SCANNED,
  FRAME_RAW_MISSING,
  FRAME_RAW_CHANGED,
  FRAME_NOT_RENDERED,
  FRAME_OUT_OF_DATE,
  FRAME_RENDERED
} frame_state;

static frame_state classify_frame(const qx_json* scan, const qx_json* frame,
                                  const qx_json* frame_look) {
  if(is_js_truthy(member(frame, "raw")) == false) return FRAME_NOT_SCANNED;
  if(is_text(member(frame_look, "raw"), "missing")) return FRAME_RAW_MISSING;
  if(is_text(member(frame_look, "raw"), "size changed"))
    return FRAME_RAW_CHANGED;
  if(is_text(member(frame_look, "out"), "rendered") == false)
    return FRAME_NOT_RENDERED;
  if(is_jpeg_recipe_out_of_date(member(scan, "stock"), member(scan, "look"),
                                frame))
    return FRAME_OUT_OF_DATE;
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

static const qx_json* frame_ppi_or_strip_ppi(const qx_json* scan,
                                             const qx_json* frame) {
  const qx_json* ppi = member(frame, "ppi");
  return ppi != NULL && ppi->type == QX_JSON_NUMBER ? ppi : member(scan, "ppi");
}

static void grow_frame_size(heap_text* words, const qx_json* scan,
                            const qx_json* frame) {
  static const double PIXELS_PER_MEGAPIXEL = 1e6;
  const qx_json* raw = member(frame, "raw");
  if(is_js_truthy(raw) == false) return;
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

static void write_tile(heap_text* out, const qx_json* scan,
                       const qx_json* frame, const qx_json* look,
                       const qx_json* libft, bool can_render) {
  const qx_json* out_record = member(frame, "out");
  const char* state = "";
  const char* act = "";
  switch(classify_frame(scan, frame, look)) {
    case FRAME_NOT_SCANNED:
      state = "not scanned";
      break;
    case FRAME_RAW_MISSING:
      state = "raw missing";
      break;
    case FRAME_RAW_CHANGED:
      state = "raw changed";
      break;
    case FRAME_NOT_RENDERED:
      state = "not rendered";
      act = "Render";
      break;
    case FRAME_OUT_OF_DATE:
      state = "out of date";
      act = "Render";
      break;
    case FRAME_RENDERED:
      state = "rendered";
      act = is_js_strictly_equal(member(out_record, "libft"), libft)
              ? ""
              : "Update look";
      break;
  }
  heap_text label = {NULL, 0, 0, false};
  grow_padded_to_two_digits(&label, member(frame, "n"));
  const qx_json* name = member(frame, "name");
  if(is_js_truthy(name)) {
    grow_text(&label, " ");
    grow_js_string_of(&label, name);
  }
  heap_text words = {NULL, 0, 0, false};
  grow_text(&words, state);
  bool is_rendered = strcmp(state, "rendered") == 0;
  if(is_rendered &&
     is_js_strictly_equal(member(out_record, "libft"), libft) == false) {
    grow_text(&words, " with libft ");
    grow_js_string_of(&words, member(out_record, "libft"));
    grow_text(&words, " (today ");
    grow_js_string_of(&words, libft);
    grow_text(&words, ")");
  }
  grow_text(out, "{\"n\":");
  const qx_json* n = member(frame, "n");
  if(n != NULL) {
    grow_json(out, n);
  } else {
    grow_text(out, "null");
  }
  grow_text(out, ",\"label\":");
  grow_json_text(out, &label);
  grow_text(out, ",\"state\":\"");
  grow_text(out, state);
  grow_text(out, "\",\"text\":");
  grow_json_text(out, &words);
  heap_text size = {NULL, 0, 0, false};
  grow_frame_size(&size, scan, frame);
  grow_text(out, ",\"size\":");
  grow_json_text(out, &size);
  if(size.ran_out_of_memory) out->ran_out_of_memory = true;
  free(size.bytes);
  grow_text(out, ",\"render\":\"");
  grow_text(out, can_render ? act : "");
  grow_text(out, "\",\"edit\":");
  grow_json_bool(out, can_render && is_text(member(look, "raw"), "ok"));
  grow_text(out, ",\"thumb\":");
  const qx_json* thumb = member(out_record, "thumb");
  if(is_text(member(look, "out"), "rendered") && thumb != NULL) {
    grow_json(out, thumb);
  } else {
    grow_text(out, "null");
  }
  grow_text(out, "}");
  if(label.ran_out_of_memory || words.ran_out_of_memory)
    out->ran_out_of_memory = true;
  free(label.bytes);
  free(words.bytes);
}

static void grow_stock_name(heap_text* text, const qx_json* stock) {
  if(stock != NULL && stock->type == QX_JSON_STRING) {
    for(uint32_t i = 0; ft_get_emulsion_at(i) != NULL; i++) {
      const ft_emulsion* emulsion = ft_get_emulsion_at(i);
      if(qx_json_string_is(stock, emulsion->id)) {
        grow_text(text, emulsion->display_name);
        return;
      }
    }
  }
  grow_js_string_of(text, stock);
}

static void replace_first_t_with_space(heap_text* text) {
  for(size_t i = 0; i < text->length; i++) {
    if(text->bytes[i] == 'T') {
      text->bytes[i] = ' ';
      break;
    }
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
  grow_stock_name(note, member(scan, "stock"));
  grow_text(note, " " MIDDLE_DOT " ");
  const qx_json* paper = member(scan, "look");
  if(is_js_truthy(paper)) {
    grow_text(note, "on ");
    grow_js_string_of(note, paper);
  } else {
    grow_text(note, "the stock's own print");
  }
  if(is_text(member(look, "proxy"), "missing")) {
    grow_text(note, " " MIDDLE_DOT " ");
    grow_js_string_of(note, member(scan, "proxy"));
    grow_text(note,
              " (the strip's balance) is missing: no frame can be "
              "rendered");
  }
}

char* qx_library_view_tiles(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* look = member(in, "look");
  const qx_json* scan = member(look, "scan");
  const qx_json* state = member(look, "state");
  const qx_json* why = member(look, "why");
  const qx_json* libft = member(in, "libft");
  heap_text note = {NULL, 0, 0, false};
  heap_text out = {NULL, 0, 0, false};
  if(is_text(state, "ok") == false) {
    bool is_read_only = is_text(state, "read-only");
    grow_text(&note, is_read_only ? "read only: " : "broken: ");
    grow_js_string_of(&note, why);
    grow_text(&note, is_read_only ? ": nothing is rendered or written here"
                                  : ": shown as it is, never written over");
    grow_text(&out, "{\"note\":");
    grow_json_text(&out, &note);
    grow_text(&out, ",\"bad\":");
    grow_json_bool(&out, is_text(state, "broken"));
    grow_text(&out, ",\"tiles\":null,\"unknown\":\"\"}");
  } else {
    bool can_render = is_js_truthy(member(in, "read_only")) == false &&
                      is_js_truthy(member(in, "writable")) &&
                      is_text(member(look, "proxy"), "ok");
    scan_note(&note, look, scan);
    grow_text(&out, "{\"note\":");
    grow_json_text(&out, &note);
    grow_text(&out, ",\"bad\":false,\"tiles\":[");
    const qx_json* looks = member(look, "frames");
    bool first = true;
    for(const qx_json* f =
          looks != NULL && looks->type == QX_JSON_ARRAY ? looks->first : NULL;
        f != NULL; f = f->next) {
      const qx_json* frame = find_frame(member(scan, "frames"), member(f, "n"));
      if(frame == NULL) continue;
      if(first == false) grow_text(&out, ",");
      first = false;
      write_tile(&out, scan, frame, f, libft, can_render);
    }
    grow_text(&out, "],\"unknown\":");
    const qx_json* unknown = member(look, "unknown");
    if(unknown != NULL &&
       unknown->type == QX_JSON_ARRAY &&
       unknown->count > 0) {
      heap_text words = {NULL, 0, 0, false};
      grow_text(&words,
                "files this scan does not name (left as they are, "
                "never used): ");
      for(const qx_json* m = unknown->first; m != NULL; m = m->next) {
        if(m->type != QX_JSON_NULL) grow_js_string_of(&words, m);
        if(m->next != NULL) grow_text(&words, ", ");
      }
      grow_json_text(&out, &words);
      if(words.ran_out_of_memory) out.ran_out_of_memory = true;
      free(words.bytes);
    } else {
      grow_text(&out, "\"\"");
    }
    grow_text(&out, "}");
  }
  if(note.ran_out_of_memory) out.ran_out_of_memory = true;
  free(note.bytes);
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
  if(f == NULL || is_js_truthy(member(f, "raw")) == false) {
    grow_text(why, "frame ");
    grow_js_string_of(why, n);
    grow_text(why, " has no raw in scan.json");
    return;
  }
  if(is_js_truthy(member(scan, "proxy")) == false) {
    grow_text(why, "scan.json names no strip proxy (the strip's balance)");
    return;
  }
  *found_frame = f;
  const qx_json* raw = member(f, "raw");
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
  const qx_json* earlier = member(frame, "earlier");
  for(const qx_json* e = earlier != NULL && earlier->type == QX_JSON_ARRAY
                           ? earlier->first
                           : NULL;
      e != NULL; e = e->next)
    if(is_heap_text(e, path)) return true;
  heap_text name = {path->bytes + OUT_FOLDER_PREFIX_BYTES,
                    path->length - OUT_FOLDER_PREFIX_BYTES, 0, false};
  for(const qx_json* listed =
        out_folder_names != NULL && out_folder_names->type == QX_JSON_ARRAY
          ? out_folder_names->first
          : NULL;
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
  grow_text(&out, "{\"why\":");
  grow_json_text(&out, &why);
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
    if(is_js_truthy(out_record)) {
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
    grow_text(&out, ",\"proxy\":");
    grow_json(&out, member(member(read, "scan"), "proxy"));
    grow_text(&out, ",\"jpg_path\":");
    grow_json_text(&out, &jpg);
    grow_text(&out, ",\"thumb_path\":");
    grow_json_text(&out, &thumb);
    size_t jpg_from = sizeof "out/" - 1;
    size_t thumb_from = sizeof "out/thumbs/" - 1;
    grow_text(&out, ",\"jpg_name\":");
    grow_json_string(&out, jpg.length > jpg_from ? jpg.bytes + jpg_from : "",
                     jpg.length > jpg_from ? jpg.length - jpg_from : 0);
    grow_text(&out, ",\"thumb_name\":");
    grow_json_string(&out,
                     thumb.length > thumb_from ? thumb.bytes + thumb_from : "",
                     thumb.length > thumb_from ? thumb.length - thumb_from : 0);
    if(base.ran_out_of_memory ||
       jpg.ran_out_of_memory ||
       thumb.ran_out_of_memory)
      out.ran_out_of_memory = true;
    free(base.bytes);
    free(jpg.bytes);
    free(thumb.bytes);
  }
  grow_text(&out, "}");
  if(why.ran_out_of_memory) out.ran_out_of_memory = true;
  free(why.bytes);
  qx_json_free(in);
  return grow_take(&out, error);
}

static void write_select_option(heap_text* out, const char* id,
                                const char* name, bool is_selected) {
  grow_text(out, "{\"id\":");
  grow_json_string(out, id, strlen(id));
  grow_text(out, ",\"name\":");
  grow_json_string(out, name, strlen(name));
  grow_text(out, ",\"selected\":");
  grow_json_bool(out, is_selected);
  grow_text(out, "}");
}

char* qx_library_view_editor(const char* text, size_t length, ft_err* error) {
  qx_json* in = qx_json_parse(text, length, error);
  if(in == NULL) return NULL;
  const qx_json* stock = member(in, "stock");
  const qx_json* look = member(in, "look");
  const qx_json* frame = member(in, "frame");
  heap_text out = {NULL, 0, 0, false};
  const char* state = "rendered";
  if(is_js_truthy(member(frame, "out")) == false) {
    state = "not rendered";
  } else if(is_jpeg_recipe_out_of_date(stock, look, frame)) {
    state = "out of date";
  }
  grow_text(&out, "{\"state\":\"");
  grow_text(&out, state);
  grow_text(&out, "\",\"films\":[");
  const ft_emulsion* own = NULL;
  for(uint32_t i = 0; ft_get_emulsion_at(i) != NULL; i++) {
    const ft_emulsion* emulsion = ft_get_emulsion_at(i);
    if(qx_json_string_is(stock, emulsion->id)) {
      own = emulsion;
      break;
    }
  }
  bool first = true;
  for(uint32_t i = 0; own != NULL && ft_get_emulsion_at(i) != NULL; i++) {
    const ft_emulsion* emulsion = ft_get_emulsion_at(i);
    if(emulsion->mode != own->mode) continue;
    if(first == false) grow_text(&out, ",");
    first = false;
    write_select_option(&out, emulsion->id, emulsion->display_name,
                        qx_json_string_is(stock, emulsion->id));
  }
  bool takes_papers_through_finish =
    own != NULL && own->print == &ft_print_module_finish;
  grow_text(&out, "],\"own\":");
  grow_text(&out, takes_papers_through_finish ? "\"The stock's own print\""
                                              : "\"No papers for this film\"");
  grow_text(&out, ",\"own_selected\":");
  grow_json_bool(&out, is_js_truthy(look) == false);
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
                        qx_json_string_is(look, paper->id));
  }
  grow_text(&out, "]}");
  qx_json_free(in);
  return grow_take(&out, error);
}

static double number_or_nan(const qx_json* object, const char* key) {
  const qx_json* value = member(object, key);
  if(value == NULL || value->type != QX_JSON_NUMBER) return NAN;
  return value->number;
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
  bool compare = is_js_truthy(member(in, "compare"));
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
  for(const qx_json* d =
        prints != NULL && prints->type == QX_JSON_ARRAY ? prints->first : NULL;
      d != NULL; d = d->next) {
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

static int merge_choices(qx_json* scan, qx_json* frame, const qx_json* want) {
  if(set_copy_or_drop_undefined(scan, "stock", member(want, "stock")) != 0)
    return -1;
  if(set_copy_or_drop_undefined(scan, "look", member(want, "look")) != 0)
    return -1;
  if(set_copy_or_drop_undefined(frame, "cmyd", member(want, "cmyd")) != 0)
    return -1;
  if(set_copy_or_drop_undefined(frame, "rotate", member(want, "rotate")) != 0)
    return -1;
  if(set_copy_or_drop_undefined(frame, "dust", member(want, "dust")) != 0)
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
      grow_text(&why, "frame ");
      grow_js_string_of(&why, member(want, "n"));
      grow_text(&why, " is no longer in scan.json");
    }
  }
  if(frame != NULL && merge_choices(scan, frame, want) != 0)
    out.ran_out_of_memory = true;
  grow_text(&out, "{\"why\":");
  grow_json_text(&out, &why);
  grow_text(&out, ",\"scan\":");
  if(frame != NULL) {
    grow_json(&out, scan);
  } else {
    grow_text(&out, "null");
  }
  grow_text(&out, "}");
  if(why.ran_out_of_memory) out.ran_out_of_memory = true;
  free(why.bytes);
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
  const qx_json* names = member(in, "names");
  double top = 0;
  for(const qx_json* m =
        names != NULL && names->type == QX_JSON_ARRAY ? names->first : NULL;
      m != NULL; m = m->next) {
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
  grow_json_text(&out, &id);
  if(number.ran_out_of_memory || id.ran_out_of_memory)
    out.ran_out_of_memory = true;
  free(number.bytes);
  free(id.bytes);
  qx_json_free(in);
  return grow_take(&out, error);
}
