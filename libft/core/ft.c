/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ft_text.h"

const char* const ft_frame_type_words[FT_FRAME_TYPE_COUNT] = {
  [FT_FRAME_FULL] = "full",
  [FT_FRAME_HALF] = "half",
  [FT_FRAME_PANORAMA] = "panorama",
  [FT_FRAME_PARTIAL] = "partial",
  [FT_FRAME_USER_EDITED] = "user"};

int32_t ft_fail(ft_err* error_or_null, const char* printf_format, ...) {
  if(error_or_null != NULL) {
    va_list values;
    va_start(values, printf_format);
    vsnprintf(error_or_null->message, sizeof error_or_null->message,
              printf_format, values);
    va_end(values);
  }
  return -1;
}

void ft_append_format(ft_text_buffer* buffer, const char* format, ...) {
  bool has_room = buffer->text != NULL && buffer->length < buffer->capacity;
  char* end = has_room ? buffer->text + buffer->length : NULL;
  size_t room = has_room ? buffer->capacity - buffer->length : 0;
  va_list values;
  va_start(values, format);
  int written = vsnprintf(end, room, format, values);
  va_end(values);
  if(written > 0) buffer->length += (size_t)written;
}
