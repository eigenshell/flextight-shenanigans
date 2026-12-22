/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_OUT_H
#define QX_OUT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

typedef struct qx_out {
  uint8_t* bytes;
  size_t length;
  size_t capacity;
} qx_out;

int32_t qx_out_reserve_more(qx_out* out, size_t more_bytes,
                            ft_err* error_or_null);

int32_t qx_out_start_again_with_room_for(qx_out* out, size_t length,
                                         ft_err* error_or_null);

int32_t qx_out_append_bytes(qx_out* out, const void* bytes, size_t length,
                            ft_err* error_or_null);

int32_t qx_out_append_vprintf(qx_out* out, const char* format,
                              va_list arguments, ft_err* error_or_null);

#ifdef __GNUC__
__attribute__((format(printf, 3, 4)))
#endif
int32_t qx_out_append_format(qx_out* out, ft_err* error_or_null,
                             const char* format, ...);

int32_t qx_out_append_json_string(qx_out* out, const char* text,
                                  ft_err* error_or_null);

void qx_out_clear(qx_out* out);

void qx_out_set_length(qx_out* out, size_t length);

void qx_out_free(qx_out* out);

#endif
