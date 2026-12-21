/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_meta.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define VALUE_BYTES_WITH_NUL 24
#define INT64_ROUNDED_DOWN_TO_A_DOUBLE 9.2e18

static bool find_last_value(const char* meta, size_t meta_length,
                            const char* key, size_t value_bytes_with_nul,
                            const char** value, size_t* value_length) {
  size_t at = 0, key_length = strlen(key);
  bool is_found = false;
  while(meta && at < meta_length) {
    const char* line = meta + at;
    const char* newline = memchr(line, '\n', meta_length - at);
    size_t line_length = newline ? (size_t)(newline - line) : meta_length - at;
    if(line_length > key_length + 1 &&
       line_length < key_length + 1 + value_bytes_with_nul &&
       memcmp(line, key, key_length) == 0 &&
       line[key_length] == '=') {
      *value = line + key_length + 1;
      *value_length = line_length - key_length - 1;
      is_found = true;
    }
    at += line_length + 1;
  }
  return is_found;
}

double qx_meta_number_or_minus1(const char* meta, size_t meta_length,
                                const char* key) {
  const char* value;
  size_t value_length;
  if(!find_last_value(meta, meta_length, key, VALUE_BYTES_WITH_NUL - 1, &value,
                      &value_length))
    return -1;
  char text[VALUE_BYTES_WITH_NUL];
  memcpy(text, value, value_length);
  text[value_length] = 0;
  return strtod(text, NULL);
}

bool qx_meta_text(const char* meta, size_t meta_length, const char* key,
                  char* text, size_t capacity) {
  const char* value;
  size_t value_length;
  text[0] = 0;
  if(!find_last_value(meta, meta_length, key, capacity, &value, &value_length))
    return false;
  memcpy(text, value, value_length);
  text[value_length] = 0;
  return true;
}

int64_t qx_meta_whole_number_or_minus1(const char* meta, size_t meta_length,
                                       const char* key) {
  double value = qx_meta_number_or_minus1(meta, meta_length, key);
  if(!(value > -INT64_ROUNDED_DOWN_TO_A_DOUBLE &&
       value < INT64_ROUNDED_DOWN_TO_A_DOUBLE))
    return -1;
  return (int64_t)value;
}
