/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_fields.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

static bool is_key_character(char character) {
  return (character >= 'a' && character <= 'z') ||
         (character >= 'A' && character <= 'Z') ||
         (character >= '0' && character <= '9') ||
         character == '_';
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static bool count_space_separated_whole_numbers(const char* value,
                                                size_t length, size_t* count) {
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

static void append_numbers_without_leading_zeros(ft_text_buffer* buffer,
                                                 const char* value,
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
    bool is_field =
      key_length > 0 &&
      key_length < line_length &&
      line[key_length] == '=' &&
      count_space_separated_whole_numbers(line + key_length + 1,
                                          line_length - key_length - 1, &count);
    if(is_field) {
      ft_append_format(buffer, "%s\"%.*s\":", is_first ? "" : ",",
                       (int)key_length, line);
      append_numbers_without_leading_zeros(buffer, line + key_length + 1,
                                           line_length - key_length - 1, count);
      is_first = false;
    }
    line += line_length;
    if(*line == '\n') line++;
  }
  ft_append_text(buffer, "}");
}

static char* rewrite_with_each_key_once(const char* json, size_t length) {
  ft_err error;
  qx_json* object = qx_json_parse(json, length, &error);
  if(object == NULL) return NULL;
  char* rewritten = qx_json_to_text(object);
  qx_json_free(object);
  return rewritten;
}

char* qx_fields_json(const char* key_value_lines) {
  ft_text_buffer count = {NULL, 0, 0};
  write_fields(key_value_lines, &count);
  char* raw = malloc(count.length + 1);
  if(raw == NULL) return NULL;
  ft_text_buffer fill = {raw, count.length + 1, 0};
  write_fields(key_value_lines, &fill);
  char* json = rewrite_with_each_key_once(raw, fill.length);
  free(raw);
  return json;
}
