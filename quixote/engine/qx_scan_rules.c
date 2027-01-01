/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_scan_rules.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_render.h"
#include "ft_text.h"
#include "qx_json.h"
#include "qx_print_rules.h"
#include "qx_text.h"

#define STANDARD_PREVIEW_HEADER_AFTER_PX "\nx=2\nbin=12\n"
#define HOLDER_CHOICE_LEFT_TO_THE_BARCODE "auto"
#define RAW_FOLDER_SLASH "raw/"
#define MOST_PREVIEW_FILE_BYTES 200
#define CMYD_CLICKS_WHEN_NONE "[0,0,0,0]"
#define TONE_WHEN_NONE "[0,0,0,0]"

#define FOR_EACH_MEMBER(m, list)                                           \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

static bool is_number(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER;
}

static bool is_string(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_STRING;
}

static bool is_missing_or_null(const qx_json* value) {
  return value == NULL || value->type == QX_JSON_NULL;
}

static const qx_json* member_for_frame(const qx_json* object,
                                       const qx_json* frame_number) {
  if(qx_json_is_object(object) == false || is_number(frame_number) == false)
    return NULL;
  char key[QX_JSON_JS_NUMBER_TEXT_BYTES];
  ft_text_buffer buffer = {key, sizeof key, 0};
  qx_json_write_js_number(frame_number->number, &buffer);
  return qx_json_get(object, key);
}

static void write_text_or_empty(const qx_json* value, ft_text_buffer* out) {
  if(is_string(value)) {
    qx_json_write_string_bytes(value->string, value->string_length, out);
  } else {
    qx_json_write_string("", out);
  }
}

static void write_holder(const qx_json* scan, ft_text_buffer* out) {
  const qx_json* holder = qx_json_get(scan, "holder");
  const qx_json* type = qx_json_get(holder, "type");
  const qx_json* choice = qx_json_get(holder, "choice");
  if(is_string(type) && qx_json_is_js_truthy(type)) {
    write_text_or_empty(type, out);
  } else if(qx_json_string_is(choice, HOLDER_CHOICE_LEFT_TO_THE_BARCODE)) {
    qx_json_write_string("", out);
  } else {
    write_text_or_empty(choice, out);
  }
}

static const ft_emulsion* first_negative_or_first_emulsion(void) {
  for(uint32_t index = 0; ft_get_emulsion_at(index) != NULL; index++) {
    const ft_emulsion* emulsion = ft_get_emulsion_at(index);
    if(emulsion->mode == FT_RENDER_NEGATIVE) return emulsion;
  }
  return ft_get_emulsion_at(0);
}

const char* qx_scan_rules_standard_stock(void) {
  const ft_emulsion* standard = first_negative_or_first_emulsion();
  return standard != NULL ? standard->id : "";
}

static const char* stock_of(const qx_json* scan) {
  const qx_json* emulsion = qx_json_get(scan, "emulsion");
  if(is_string(emulsion) && qx_json_is_js_truthy(emulsion))
    return emulsion->string;
  const ft_emulsion* standard = first_negative_or_first_emulsion();
  return standard != NULL ? standard->id : "";
}

static bool is_slide_stock(const char* stock) {
  const ft_emulsion* emulsion = ft_find_emulsion(stock);
  return emulsion != NULL && emulsion->mode == FT_RENDER_SLIDE;
}

static int32_t call_facts(const qx_json* in, ft_text_buffer* out) {
  const qx_json* scan = qx_json_get(in, "scan");
  const char* stock = stock_of(scan);
  ft_append_text(out, "{\"holder\":");
  write_holder(scan, out);
  ft_append_text(out, ",\"emulsion\":");
  qx_json_write_string(stock, out);
  ft_append_text(
    out, is_slide_stock(stock) ? ",\"film\":\"slide\"}" : ",\"film\":\"neg\"}");
  return 0;
}

static bool is_plain_file_name(const qx_json* value) {
  if(is_string(value) == false ||
     value->string_length == 0 ||
     value->string_length > MOST_PREVIEW_FILE_BYTES ||
     value->string[0] == '.')
    return false;
  for(size_t at = 0; at < value->string_length; at++)
    if(value->string[at] == '/' || value->string[at] == '\\') return false;
  return true;
}

static size_t stem_length_of(const char* name, size_t length) {
  size_t stem = length;
  for(size_t at = length; at > 0; at--) {
    if(name[at - 1] == '.') {
      stem = at - 1;
      break;
    }
  }
  return stem;
}

static bool is_the_name(const char* text, size_t length, const char* name,
                        size_t name_length) {
  return length == name_length && memcmp(text, name, length) == 0;
}

static int64_t number_after_stem(const char* text, size_t length,
                                 const char* given, size_t stem,
                                 size_t given_length) {
  size_t ending = given_length - stem;
  size_t digits = length > stem + 1 + ending ? length - stem - 1 - ending : 0;
  if(digits < 3 ||
     digits > 9 ||
     memcmp(text, given, stem) != 0 ||
     text[stem] != '_' ||
     memcmp(text + length - ending, given + stem, ending) != 0)
    return 0;
  int64_t number = 0;
  for(size_t at = 0; at < digits; at++) {
    char digit = text[stem + 1 + at];
    if(digit < '0' || digit > '9') return 0;
    number = number * 10 + (digit - '0');
  }
  return number;
}

static int64_t highest_kept_number(const qx_json* names, const qx_json* given,
                                   size_t stem, bool* is_present) {
  int64_t highest = 1;
  FOR_EACH_MEMBER(name, names) {
    if(is_string(name) == false) continue;
    if(is_the_name(name->string, name->string_length, given->string,
                   given->string_length))
      *is_present = true;
    int64_t number =
      number_after_stem(name->string, name->string_length, given->string, stem,
                        given->string_length);
    if(number > highest) highest = number;
  }
  return highest;
}

static void write_next_preview_file(const qx_json* in, const qx_json* given,
                                    char* name, size_t capacity) {
  const qx_json* names = qx_json_get(in, "names");
  size_t stem = stem_length_of(given->string, given->string_length);
  bool is_present = false;
  int64_t highest = 1;
  if(names != NULL && names->type == QX_JSON_ARRAY)
    highest = highest_kept_number(names, given, stem, &is_present);
  if(is_present == false) {
    memcpy(name, given->string, given->string_length);
    name[given->string_length] = '\0';
    return;
  }
  memcpy(name, given->string, stem);
  snprintf(name + stem, capacity - stem, "_%03lld%s", (long long)highest + 1,
           given->string + stem);
}

static int32_t call_proxy(const qx_json* in, ft_text_buffer* out,
                          ft_err* error) {
  const qx_json* scan = qx_json_get(in, "scan");
  const qx_json* given = qx_json_get(in, "preview_file");
  bool is_given = given != NULL;
  if(is_given && is_plain_file_name(given) == false)
    return ft_fail(error, "proxy: preview_file is not a plain file name");
  char file[MOST_PREVIEW_FILE_BYTES + 16];
  char proxy[sizeof RAW_FOLDER_SLASH + sizeof file];
  const char* file_name = QX_SCAN_RULES_PREVIEW_FILE;
  if(is_given) {
    write_next_preview_file(in, given, file, sizeof file);
    file_name = file;
  }
  size_t folder = sizeof RAW_FOLDER_SLASH - 1;
  memcpy(proxy, RAW_FOLDER_SLASH, folder);
  size_t file_length = strlen(file_name);
  memcpy(proxy + folder, file_name, file_length);
  ft_append_text(out, "{\"words\":{\"holder\":");
  write_holder(scan, out);
  ft_append_text(out, ",\"scan\":");
  write_text_or_empty(qx_json_get(in, "id"), out);
  ft_append_text(out, ",\"emulsion\":");
  qx_json_write_string(stock_of(scan), out);
  ft_append_text(out, ",\"preview\":\"strip\"},\"file\":");
  qx_json_write_string_bytes(file_name, file_length, out);
  ft_append_text(out, ",\"proxy\":");
  qx_json_write_string_bytes(proxy, folder + file_length, out);
  ft_append_text(out, "}");
  return 0;
}

static bool has_line_starting(const char* text, size_t length,
                              const char* start) {
  size_t start_length = strlen(start);
  for(size_t at = 0; at < length; at++) {
    bool is_line_start =
      at == 0 || text[at - 1] == '\n' || text[at - 1] == '\r';
    if(is_line_start &&
       length - at >= start_length &&
       memcmp(text + at, start, start_length) == 0)
      return true;
  }
  return false;
}

static bool is_whole_preview_header(const char* head, size_t head_bytes) {
  return has_line_starting(head, head_bytes, "px=") &&
         has_line_starting(head, head_bytes, "x=") &&
         has_line_starting(head, head_bytes, "bin=");
}

char* qx_scan_rules_part_header(const char* part_head_or_null,
                                size_t part_head_bytes,
                                double preview_px_or_0) {
  const char* head = part_head_or_null != NULL ? part_head_or_null : "";
  size_t head_bytes = part_head_or_null != NULL ? part_head_bytes : 0;
  char standard[2 * QX_JSON_JS_NUMBER_TEXT_BYTES];
  ft_text_buffer header = {standard, sizeof standard, 0};
  if(is_whole_preview_header(head, head_bytes) == false) {
    ft_append_text(&header, "px=");
    if(preview_px_or_0 != 0 && !isnan(preview_px_or_0)) {
      qx_json_write_js_number(preview_px_or_0, &header);
    } else {
      qx_json_write_js_whole(QX_SCAN_RULES_STANDARD_PREVIEW_PX, &header);
    }
    ft_append_text(&header, STANDARD_PREVIEW_HEADER_AFTER_PX);
  }
  char* whole = malloc(header.length + head_bytes + 1);
  if(whole == NULL) return NULL;
  memcpy(whole, standard, header.length);
  if(head_bytes > 0) memcpy(whole + header.length, head, head_bytes);
  whole[header.length + head_bytes] = 0;
  return whole;
}

static int32_t call_header(const qx_json* in, ft_text_buffer* out) {
  const qx_json* head = qx_json_get(in, "head");
  const qx_json* px = qx_json_get(in, "px");
  bool has_head = is_string(head);
  char* whole = qx_scan_rules_part_header(has_head ? head->string : NULL,
                                          has_head ? head->string_length : 0,
                                          is_number(px) ? px->number : 0);
  if(whole == NULL) return -1;
  ft_append_text(out, "{\"header\":");
  qx_json_write_string(whole, out);
  ft_append_text(out, "}");
  free(whole);
  return 0;
}

static void write_member(const char* key, ft_text_buffer* out) {
  ft_append_text(out, ",\"");
  ft_append_text(out, key);
  ft_append_text(out, "\":");
}

static void write_copy_or(const qx_json* value, bool use_value,
                          const char* otherwise, ft_text_buffer* out) {
  if(use_value) {
    qx_json_write(value, out);
  } else {
    ft_append_text(out, otherwise);
  }
}

static void write_print(const qx_json* print, const qx_json* start_paper,
                        const qx_json* frame, ft_text_buffer* out) {
  const qx_json* name = member_for_frame(qx_json_get(print, "name"), frame);
  const qx_json* cmyd = member_for_frame(qx_json_get(print, "cmyd"), frame);
  const qx_json* tone = member_for_frame(qx_json_get(print, "tone"), frame);
  const qx_json* rotate = member_for_frame(qx_json_get(print, "rotate"), frame);
  const qx_json* paper = member_for_frame(qx_json_get(print, "paper"), frame);
  if(paper == NULL) paper = start_paper;
  ft_append_text(out, ",\"print\":{");
  if(name != NULL) {
    ft_append_text(out, "\"name\":");
    qx_json_write(name, out);
    ft_append_text(out, ",");
  }
  ft_append_text(out, "\"cmyd\":");
  write_copy_or(cmyd, qx_json_is_js_truthy(cmyd), CMYD_CLICKS_WHEN_NONE, out);
  ft_append_text(out, ",\"tone\":");
  write_copy_or(tone, qx_json_is_js_truthy(tone), TONE_WHEN_NONE, out);
  ft_append_text(out, ",\"rotate\":");
  write_copy_or(rotate, qx_json_is_js_truthy(rotate), "0", out);
  if(paper != NULL) {
    write_member("paper", out);
    qx_json_write(paper, out);
  }
  ft_append_text(out, "}");
}

static void write_frame_entry(const qx_json* in, const qx_json* frame,
                              ft_text_buffer* out) {
  const qx_json* decision =
    member_for_frame(qx_json_get(in, "decision"), frame);
  const qx_json* ppi = member_for_frame(qx_json_get(in, "ppi"), frame);
  const qx_json* probe =
    member_for_frame(qx_json_get(in, "focus_probe"), frame);
  const qx_json* fastest = member_for_frame(qx_json_get(in, "fastest"), frame);
  const qx_json* dust = member_for_frame(qx_json_get(in, "dust"), frame);
  const qx_json* detail = member_for_frame(qx_json_get(in, "detail"), frame);
  const qx_json* print = qx_json_get(in, "print");
  if(qx_json_is_js_truthy(ppi) == false) ppi = qx_json_get(in, "scan_ppi");
  ft_append_text(out, "{\"n\":");
  qx_json_write(frame, out);
  if(decision != NULL) {
    write_member("decision", out);
    qx_json_write(decision, out);
  }
  if(ppi != NULL) {
    write_member("ppi", out);
    qx_json_write(ppi, out);
  }
  write_member("focus_probe", out);
  bool is_probe_on = qx_json_is_js_truthy(qx_json_get(in, "focus_probe_on"));
  write_copy_or(probe, is_missing_or_null(probe) == false,
                is_probe_on ? "1" : "0", out);
  write_member("fastest", out);
  ft_append_text(out, qx_json_is_js_truthy(fastest) ? "true" : "false");
  write_member("hdr", out);
  ft_append_text(out, "false");
  write_member("dust", out);
  ft_append_text(out, qx_json_is_js_truthy(dust) ? "true" : "false");
  write_member("detail", out);
  write_copy_or(detail, qx_json_is_js_truthy(detail),
                QX_PRINT_RULES_NOISE_REDUCTION_ON, out);
  if(qx_json_is_js_truthy(print))
    write_print(print, qx_json_get(qx_json_get(in, "film"), "paper"), frame,
                out);
  ft_append_text(out, "}");
}

static int32_t call_sync(const qx_json* in, ft_text_buffer* out) {
  bool is_first = true;
  ft_append_text(out, "{\"op\":\"sync\",\"frames\":[");
  FOR_EACH_MEMBER(frame, qx_json_get(in, "frames")) {
    if(is_number(frame) == false) continue;
    if(is_first == false) ft_append_text(out, ",");
    is_first = false;
    write_frame_entry(in, frame, out);
  }
  ft_append_text(out, "]");
  const qx_json* film = qx_json_get(in, "film");
  if(film != NULL) {
    ft_append_text(out, ",\"film\":");
    qx_json_write(film, out);
  }
  ft_append_text(out, "}");
  return 0;
}

typedef enum call_kind {
  CALL_FACTS,
  CALL_HEADER,
  CALL_SYNC,
  CALL_PROXY,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "facts",
  "header",
  "sync",
  "proxy",
};

static int32_t write_call(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  const qx_json_call* call = context;
  switch((call_kind)call->kind) {
    case CALL_FACTS:
      return call_facts(call->in, out);
    case CALL_HEADER:
      return call_header(call->in, out) == 0 ? 0
                                             : ft_fail(error, "out of memory");
    case CALL_SYNC:
      return call_sync(call->in, out);
    case CALL_PROXY:
      return call_proxy(call->in, out, error);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_scan_rules(const char* call_name, const char* facts_json,
                    size_t facts_json_bytes, ft_err* error) {
  return qx_json_run_call(CALL_NAMES, CALL_COUNT, "scan rule", call_name,
                          facts_json, facts_json_bytes, write_call, error);
}
