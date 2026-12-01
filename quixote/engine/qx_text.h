/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_TEXT_H
#define QX_TEXT_H

#include <stdint.h>

#include "ft.h"
#include "ft_text.h"

typedef int32_t qx_write_function(const void* context, ft_text_buffer* buffer,
                                  ft_err* error_or_null);

char* qx_write_into_new_text(qx_write_function* write, const void* context,
                             ft_err* error_or_null);

#endif
