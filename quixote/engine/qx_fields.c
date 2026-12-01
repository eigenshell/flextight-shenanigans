/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_fields: the engine's key=value texts as JSON (qx_fields.h). */
#include "qx_fields.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* a letter, a digit or _ */
static bool is_key_character(char character) {
  return (character >= 'a' && character <= 'z') ||
         (character >= 'A' && character <= 'Z') ||
         (character >= '0' && character <= '9') ||
         character == '_';
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

/* Whether value (length bytes) is whole numbers, one space between:
 * how many in *count. */
static bool count_numbers(const char* value, size_t length, size_t* count) {
  *count = 0;
  size_t at = 0;
  while(at < length) {
    if(*count > 0) {
      if(value[at] != ' ') return false;
      at++;
    }
    if(at < length && value[at] == '-') at++;
    size_t digits = 0;
    while(at < length && is_digit(value[at])) {
      at++;
      digits++;
    }
    if(digits == 0) return false;
    *count += 1;
  }
  return *count > 0;
}

/* value's numbers (count_numbers said yes) as JSON: leading zeros
 * dropped, so JSON reads them */
static void append_numbers(ft_text_buffer* buffer, const char* value,
                           size_t length, size_t count) {
  if(count > 1) ft_append_text(buffer, "[");
  size_t at = 0;
  for(size_t i = 0; i < count; i++) {
    if(i > 0) {
      ft_append_text(buffer, ",");
      at++;
    }
    if(value[at] == '-') {
      ft_append_text(buffer, "-");
      at++;
    }
    size_t end = at;
    while(end < length && is_digit(value[end])) end++;
    while(at + 1 < end && value[at] == '0') at++;
    ft_append_format(buffer, "%.*s", (int)(end - at), value + at);
    at = end;
  }
  if(count > 1) ft_append_text(buffer, "]");
}

/* the lines that are fields, as one JSON object (a key may come twice) */
static void write_fields(const char* text, ft_text_buffer* buffer) {
  ft_append_text(buffer, "{");
  bool is_first = true;
  const char* line = text;
  while(*line != '\0') {
    size_t line_length = strcspn(line, "\n");
    size_t key_length = 0;
    while(key_length < line_length && is_key_character(line[key_length]))
      key_length++;
    size_t count = 0;
    bool is_field = key_length > 0 &&
                    key_length < line_length &&
                    line[key_length] == '=' &&
                    count_numbers(line + key_length + 1,
                                  line_length - key_length - 1, &count);
    if(is_field) {
      ft_append_format(buffer, "%s\"%.*s\":", is_first ? "" : ",",
                       (int)key_length, line);
      append_numbers(buffer, line + key_length + 1,
                     line_length - key_length - 1, count);
      is_first = false;
    }
    line += line_length;
    if(*line == '\n') line++;
  }
  ft_append_text(buffer, "}");
}

char* qx_fields_json(const char* text) {
  ft_text_buffer count = {NULL, 0, 0};
  write_fields(text, &count);
  char* raw = malloc(count.length + 1);
  if(raw == NULL) return NULL;
  ft_text_buffer fill = {raw, count.length + 1, 0};
  write_fields(text, &fill);
  /* read back and written again: a key given twice once, as JSON.parse
   * keeps it */
  ft_err error;
  qx_json* object = qx_json_parse(raw, fill.length, &error);
  free(raw);
  if(object == NULL) return NULL;
  char* json = qx_json_to_text(object);
  qx_json_free(object);
  return json;
}
