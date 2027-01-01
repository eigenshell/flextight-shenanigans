/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_print_rules.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

#define FOR_EACH_MEMBER(m, list)                                           \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

#define NUMBER_TEXT_BYTES QX_JSON_JS_NUMBER_TEXT_BYTES

typedef struct text_slice {
  const char* bytes;
  size_t length;
} text_slice;

static bool is_string(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_STRING;
}

static bool is_js_trim_space(uint32_t code_point) {
  return (code_point >= 0x09 && code_point <= 0x0d) ||
         code_point == 0x20 ||
         code_point == 0xa0 ||
         code_point == 0x1680 ||
         (code_point >= 0x2000 && code_point <= 0x200a) ||
         code_point == 0x2028 ||
         code_point == 0x2029 ||
         code_point == 0x202f ||
         code_point == 0x205f ||
         code_point == 0x3000 ||
         code_point == 0xfeff;
}

static bool is_utf8_continuation(char byte) {
  return ((unsigned char)byte & 0xc0) == 0x80;
}

static size_t utf8_length_of_lead(char lead) {
  unsigned char byte = (unsigned char)lead;
  if(byte < 0x80) return 1;
  if(byte < 0xe0) return 2;
  return byte < 0xf0 ? 3 : 4;
}

static uint32_t code_point_of(const char* bytes, size_t length) {
  static const unsigned char LEAD_BITS_BY_LENGTH[] = {0, 0x7f, 0x1f, 0x0f,
                                                      0x07};
  uint32_t code_point = (unsigned char)bytes[0] & LEAD_BITS_BY_LENGTH[length];
  for(size_t index = 1; index < length; index++)
    code_point = (code_point << 6) | ((unsigned char)bytes[index] & 0x3f);
  return code_point;
}

static size_t space_length_at_start(text_slice text) {
  if(text.length == 0) return 0;
  size_t length = utf8_length_of_lead(text.bytes[0]);
  if(length > text.length) return 0;
  return is_js_trim_space(code_point_of(text.bytes, length)) ? length : 0;
}

static size_t space_length_at_end(text_slice text) {
  size_t length = 1;
  while(length < text.length &&
        length < 4 &&
        is_utf8_continuation(text.bytes[text.length - length]))
    length++;
  if(length > text.length) return 0;
  const char* last = text.bytes + text.length - length;
  if(utf8_length_of_lead(last[0]) != length) return 0;
  return is_js_trim_space(code_point_of(last, length)) ? length : 0;
}

static text_slice trimmed_as_js_trims(const qx_json* typed) {
  text_slice text = {"", 0};
  if(is_string(typed)) text = (text_slice){typed->string, typed->string_length};
  for(size_t space = space_length_at_start(text); space > 0;
      space = space_length_at_start(text)) {
    text.bytes += space;
    text.length -= space;
  }
  for(size_t space = space_length_at_end(text); space > 0;
      space = space_length_at_end(text)) {
    text.length -= space;
  }
  return text;
}

typedef struct auto_name_parts {
  const qx_json* strip;
  const qx_json* n;
} auto_name_parts;

static int32_t write_auto_name(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const auto_name_parts* parts = context;
  char number[NUMBER_TEXT_BYTES + sizeof "undefined"];
  ft_text_buffer number_text = {number, sizeof number, 0};
  qx_json_write_js_text(parts->n, &number_text);
  qx_json_write_js_text(parts->strip, out);
  ft_append_text(out, QX_PRINT_RULES_AUTO_NAME_JOIN);
  bool is_digits = parts->n != NULL && parts->n->type == QX_JSON_NUMBER;
  for(size_t digits = strlen(number);
      is_digits && digits < QX_PRINT_RULES_AUTO_NAME_DIGITS; digits++)
    ft_append_text(out, "0");
  ft_append_text(out, number);
  return 0;
}

static char* new_auto_name(const qx_json* strip, const qx_json* n,
                           ft_err* error) {
  auto_name_parts parts = {strip, n};
  return qx_write_into_new_text(write_auto_name, &parts, error);
}

static int32_t call_detail(const qx_json* in, ft_text_buffer* out) {
  ft_append_text(out, qx_json_is_js_truthy(qx_json_get(in, "on"))
                        ? QX_PRINT_RULES_NOISE_REDUCTION_ON
                        : QX_PRINT_RULES_NOISE_REDUCTION_OFF);
  return 0;
}

static int32_t call_reset(ft_text_buffer* out) {
  ft_append_text(out, "{\"cmyd\":" QX_PRINT_RULES_CLICKS_RESET
                      ",\"tone\":" QX_PRINT_RULES_TONE_RESET
                      ",\"detail\":" QX_PRINT_RULES_NOISE_REDUCTION_ON
                      ",\"dust\":true}");
  return 0;
}

static int32_t call_name(const qx_json* in, ft_text_buffer* out,
                         ft_err* error) {
  char* auto_name =
    new_auto_name(qx_json_get(in, "strip"), qx_json_get(in, "n"), error);
  if(auto_name == NULL) return ft_fail(error, "out of memory");
  text_slice typed = trimmed_as_js_trims(qx_json_get(in, "typed"));
  bool is_the_auto_name = typed.length == strlen(auto_name) &&
                          memcmp(typed.bytes, auto_name, typed.length) == 0;
  ft_append_text(out, "{\"name\":");
  qx_json_write_string_bytes(typed.bytes, is_the_auto_name ? 0 : typed.length,
                             out);
  ft_append_text(out, ",\"auto\":");
  qx_json_write_string(auto_name, out);
  ft_append_text(out, "}");
  free(auto_name);
  return 0;
}

static int32_t call_names(const qx_json* in, ft_text_buffer* out,
                          ft_err* error) {
  const qx_json* strip = qx_json_get(in, "strip");
  bool is_first = true;
  ft_append_text(out, "{\"auto\":[");
  FOR_EACH_MEMBER(n, qx_json_get(in, "frames")) {
    char* auto_name = new_auto_name(strip, n, error);
    if(auto_name == NULL) return ft_fail(error, "out of memory");
    if(is_first == false) ft_append_text(out, ",");
    is_first = false;
    qx_json_write_string(auto_name, out);
    free(auto_name);
  }
  ft_append_text(out, "]}");
  return 0;
}

static bool is_at(const qx_json* four_sliders_or_null, const char* reset) {
  char now[4 * QX_JSON_JS_NUMBER_TEXT_BYTES] = "";
  ft_text_buffer now_text = {now, sizeof now, 0};
  if(four_sliders_or_null == NULL) return true;
  qx_json_write(four_sliders_or_null, &now_text);
  return strcmp(now, reset) == 0;
}

static bool is_not_adjusted_yet(const qx_json* frame) {
  return is_at(qx_json_get(frame, "cmyd"), QX_PRINT_RULES_CLICKS_RESET) &&
         is_at(qx_json_get(frame, "tone"), QX_PRINT_RULES_TONE_RESET);
}

static bool is_frame(const qx_json* frame, const qx_json* n) {
  const qx_json* frame_n = qx_json_get(frame, "n");
  return frame_n != NULL && n != NULL && frame_n->number == n->number;
}

static const char* why_nothing_is_copied(bool is_source_adjusted, size_t others,
                                         size_t others_not_adjusted) {
  if(is_source_adjusted == false)
    return "nothing to copy: this frame's sliders are all at 0";
  if(others == 0) return "there is no other frame to copy to";
  if(others_not_adjusted == 0)
    return "every other frame has its own colour or tone already";
  return "";
}

static int32_t call_copy(const qx_json* in, ft_text_buffer* out) {
  const qx_json* source_n = qx_json_get(in, "n");
  bool is_source_adjusted = false;
  size_t others = 0;
  size_t others_not_adjusted = 0;
  ft_append_text(out, "{\"to\":[");
  FOR_EACH_MEMBER(frame, qx_json_get(in, "frames")) {
    if(is_frame(frame, source_n)) {
      is_source_adjusted = is_not_adjusted_yet(frame) == false;
      continue;
    }
    others++;
    if(is_not_adjusted_yet(frame) == false) continue;
    if(others_not_adjusted > 0) ft_append_text(out, ",");
    others_not_adjusted++;
    qx_json_write_js_text(qx_json_get(frame, "n"), out);
  }
  ft_append_format(out, "],\"left\":%lu,\"why\":",
                   (unsigned long)(others - others_not_adjusted));
  qx_json_write_string(
    why_nothing_is_copied(is_source_adjusted, others, others_not_adjusted),
    out);
  ft_append_text(out, "}");
  return 0;
}

typedef enum call_kind {
  CALL_DETAIL,
  CALL_RESET,
  CALL_NAME,
  CALL_AUTO_NAMES,
  CALL_COPY,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "detail", "reset", "name", "names", "copy",
};

static int32_t write_call(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  const qx_json_call* call = context;
  switch((call_kind)call->kind) {
    case CALL_DETAIL:
      return call_detail(call->in, out);
    case CALL_RESET:
      return call_reset(out);
    case CALL_NAME:
      return call_name(call->in, out, error);
    case CALL_AUTO_NAMES:
      return call_names(call->in, out, error);
    case CALL_COPY:
      return call_copy(call->in, out);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_print_rules(const char* call_name, const char* facts_json,
                     size_t facts_json_bytes, ft_err* error) {
  return qx_json_run_call(CALL_NAMES, CALL_COUNT, "print rule", call_name,
                          facts_json, facts_json_bytes, write_call, error);
}
