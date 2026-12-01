/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DMAX_TEXT_H
#define FT_DMAX_TEXT_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_dmax_cal.h"

int32_t ft_parse_dmax_table(ft_dmax_table* table_replaced_or_untouched,
                            const char* dmax_txt, size_t text_length,
                            ft_err* error);

size_t ft_format_dmax_table(const ft_dmax_table* table, char* dmax_txt_out,
                            size_t capacity);

#endif
