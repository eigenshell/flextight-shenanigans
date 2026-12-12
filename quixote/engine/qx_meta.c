/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_meta.h"

#include <stdlib.h>
#include <string.h>

#define VALUE_BYTES_WITH_NUL 24
#define INT64_ROUNDED_DOWN_TO_A_DOUBLE 9.2e18

double qx_meta_number_or_minus1(const char* meta, size_t meta_length,
                                const char* key) {
  size_t at = 0, key_length = strlen(key);
  double value = -1;
  while(meta && at < meta_length) {
    const char* line = meta + at;
    const char* newline = memchr(line, '\n', meta_length - at);
    size_t line_length = newline ? (size_t)(newline - line) : meta_length - at;
    if(line_length > key_length + 1 &&
       line_length < key_length + VALUE_BYTES_WITH_NUL &&
       memcmp(line, key, key_length) == 0 &&
       line[key_length] == '=') {
      char text[VALUE_BYTES_WITH_NUL];
      memcpy(text, line + key_length + 1, line_length - key_length - 1);
      text[line_length - key_length - 1] = 0;
      value = strtod(text, NULL);
    }
    at += line_length + 1;
  }
  return value;
}

int64_t qx_meta_whole_number_or_minus1(const char* meta, size_t meta_length,
                                       const char* key) {
  double value = qx_meta_number_or_minus1(meta, meta_length, key);
  if(!(value > -INT64_ROUNDED_DOWN_TO_A_DOUBLE &&
       value < INT64_ROUNDED_DOWN_TO_A_DOUBLE))
    return -1;
  return (int64_t)value;
}
