/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_format.h"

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
    ft_format_list(error_or_null->message, sizeof error_or_null->message,
                   printf_format, values);
    va_end(values);
  }
  return -1;
}
