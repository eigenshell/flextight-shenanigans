/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_format.h"

const char* const ft_frame_type_words[FT_FRAME_TYPE_COUNT] = {
  [FT_FRAME_FULL] = "full",
  [FT_FRAME_HALF] = "half",
  [FT_FRAME_PANORAMA] = "panorama",
  [FT_FRAME_PARTIAL] = "partial",
  [FT_FRAME_USER_EDITED] = "user"};

int32_t ft_fail(ft_err* error_or_null, const char* printf_format, ...) {
  if(error_or_null != NULL) {
    char message_that_may_quote_the_old_one[sizeof error_or_null->message];
    va_list values;
    va_start(values, printf_format);
    ft_format_list(message_that_may_quote_the_old_one,
                   sizeof message_that_may_quote_the_old_one, printf_format,
                   values);
    va_end(values);
    memcpy(error_or_null->message, message_that_may_quote_the_old_one,
           sizeof error_or_null->message);
  }
  return -1;
}
