/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ft_text.h"

const char* const ft_frame_type_words[FT_FRAME_TYPE_COUNT] = {
  "full", "half", "panorama", "partial", "user"};

int32_t ft_fail(ft_err* error, const char* format, ...) {
  if(error != NULL) {
    /* va_list walks the "..." values; vsnprintf formats them like
     * snprintf and never writes past the end of message */
    va_list values;
    va_start(values, format);
    vsnprintf(error->message, sizeof error->message, format, values);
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
  /* safe: only added when not negative */
  if(written > 0) buffer->length += (size_t)written;
}
