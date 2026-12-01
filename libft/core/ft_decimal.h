/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DECIMAL_H
#define FT_DECIMAL_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_text.h"

void ft_append_decimal(ft_text_buffer* buffer, double finite_value,
                       char printf_letter, int32_t precision,
                       bool has_alternate_form);

#endif
