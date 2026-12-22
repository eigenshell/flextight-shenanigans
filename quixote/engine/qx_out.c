/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_out.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QX_OUT_FIRST_CAPACITY_BYTES 1024

int32_t qx_out_reserve_more(qx_out* out, size_t more_bytes,
                            ft_err* error_or_null) {
  size_t needed_bytes = out->length + more_bytes + 1;
  size_t capacity_bytes =
    out->capacity ? out->capacity : QX_OUT_FIRST_CAPACITY_BYTES;
  uint8_t* grown;
  if(needed_bytes <= out->capacity) return 0;
  while(capacity_bytes < needed_bytes) capacity_bytes *= 2;
  grown = realloc(out->bytes, capacity_bytes);
  if(!grown) return ft_fail(error_or_null, "out of memory");
  out->bytes = grown;
  out->capacity = capacity_bytes;
  return 0;
}

int32_t qx_out_start_again_with_room_for(qx_out* out, size_t length,
                                         ft_err* error_or_null) {
  qx_out_free(out);
  out->bytes = malloc(length + 1);
  if(!out->bytes) return ft_fail(error_or_null, "out of memory");
  out->capacity = length + 1;
  return 0;
}

int32_t qx_out_append_bytes(qx_out* out, const void* bytes, size_t length,
                            ft_err* error_or_null) {
  if(qx_out_reserve_more(out, length, error_or_null) != 0) return -1;
  if(length > 0) memcpy(out->bytes + out->length, bytes, length);
  out->length += length;
  return 0;
}

int32_t qx_out_append_vprintf(qx_out* out, const char* format,
                              va_list arguments, ft_err* error_or_null) {
  va_list counting;
  va_list writing;
  int needed_bytes;
  va_copy(counting, arguments);
  needed_bytes = vsnprintf(NULL, 0, format, counting);
  va_end(counting);
  if(needed_bytes < 0) return ft_fail(error_or_null, "out of memory");
  if(qx_out_reserve_more(out, (size_t)needed_bytes, error_or_null) != 0)
    return -1;
  va_copy(writing, arguments);
  vsnprintf((char*)out->bytes + out->length, (size_t)needed_bytes + 1, format,
            writing);
  va_end(writing);
  out->length += (size_t)needed_bytes;
  return 0;
}

int32_t qx_out_append_format(qx_out* out, ft_err* error_or_null,
                             const char* format, ...) {
  va_list arguments;
  int32_t status;
  va_start(arguments, format);
  status = qx_out_append_vprintf(out, format, arguments, error_or_null);
  va_end(arguments);
  return status;
}

int32_t qx_out_append_json_string(qx_out* out, const char* text,
                                  ft_err* error_or_null) {
  int32_t status = qx_out_append_bytes(out, "\"", 1, error_or_null);
  for(; *text && status == 0; text++) {
    unsigned char character = (unsigned char)*text;
    if(character == '"' || character == '\\') {
      char escaped[2] = {'\\', (char)character};
      status = qx_out_append_bytes(out, escaped, 2, error_or_null);
    } else if(character < 32) {
      char escaped[7];
      snprintf(escaped, sizeof escaped, "\\u%04x", character);
      status = qx_out_append_bytes(out, escaped, 6, error_or_null);
    } else {
      status = qx_out_append_bytes(out, &character, 1, error_or_null);
    }
  }
  if(status != 0) return status;
  return qx_out_append_bytes(out, "\"", 1, error_or_null);
}

void qx_out_clear(qx_out* out) {
  out->length = 0;
  if(out->bytes) out->bytes[0] = 0;
}

void qx_out_set_length(qx_out* out, size_t length) { out->length = length; }

void qx_out_free(qx_out* out) {
  free(out->bytes);
  out->bytes = NULL;
  out->length = 0;
  out->capacity = 0;
}
