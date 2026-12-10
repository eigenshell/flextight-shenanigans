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
  for(size_t digits = strlen(number); digits < QX_PRINT_RULES_AUTO_NAME_DIGITS;
      digits++)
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
                      ",\"detail\":" QX_PRINT_RULES_NOISE_REDUCTION_ON
                      ",\"dust\":false}");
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

typedef enum call_kind {
  CALL_DETAIL,
  CALL_RESET,
  CALL_NAME,
  CALL_AUTO_NAMES,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "detail",
  "reset",
  "name",
  "names",
};

typedef struct print_call {
  call_kind kind;
  const qx_json* in;
} print_call;

static int32_t write_call(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  const print_call* call = context;
  switch(call->kind) {
    case CALL_DETAIL:
      return call_detail(call->in, out);
    case CALL_RESET:
      return call_reset(out);
    case CALL_NAME:
      return call_name(call->in, out, error);
    case CALL_AUTO_NAMES:
      return call_names(call->in, out, error);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_print_rules(const char* call_name, const char* facts_json,
                     size_t facts_json_bytes, ft_err* error) {
  if(error != NULL) error->message[0] = 0;
  size_t kind = 0;
  while(kind < CALL_COUNT && strcmp(CALL_NAMES[kind], call_name) != 0) kind++;
  if(kind == CALL_COUNT) {
    ft_fail(error, "no print rule %s", call_name);
    return NULL;
  }
  qx_json* in = qx_json_parse(facts_json, facts_json_bytes, error);
  if(in == NULL) return NULL;
  print_call run = {(call_kind)kind, in};
  char* said = qx_write_into_new_text(write_call, &run, error);
  if(said == NULL && error != NULL && error->message[0] == 0)
    ft_fail(error, "out of memory");
  qx_json_free(in);
  return said;
}
