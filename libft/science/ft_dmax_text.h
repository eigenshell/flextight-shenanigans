/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The measured Dmax file (dmax.txt, kept per scanner) from and to text
 * in memory. Apart from ft_dmax_cal.c, which stays pure: these need
 * sscanf and snprintf. One row per optical scale, oldest first:
 *
 *   # scale dark_lines white_lines dark_r dark_g dark_b span_r span_g
 *   #   span_b sigma_r sigma_g sigma_b taken
 *   6300 185 53 330.12 329.80 331.02 3315.20 1988.41 2121.30 3.15 3.13
 *     3.20 2026-11-17
 *
 * (one line per row; wrapped here). taken is one word, "-" for none.
 * Dmax is not stored: it is log10(span / sigma). */
#ifndef FT_DMAX_TEXT_H
#define FT_DMAX_TEXT_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_dmax_cal.h"

/* Read a dmax.txt into table (its rows replaced).
 *
 * Returns 0, or -1 with error filled and table untouched when a line is
 * not a row, a value is out of range, or there are more than
 * FT_DMAX_TABLE_MAX rows. Empty text is an empty table. */
int32_t ft_parse_dmax_table(ft_dmax_table* table, const char* text,
                            size_t text_length, ft_err* error);

/* Write table as a dmax.txt into text (NUL-terminated when capacity is
 * at least 1). Returns the length the whole text needs, as snprintf: a
 * result of capacity or more means it was cut short. */
size_t ft_format_dmax_table(const ft_dmax_table* table, char* text,
                            size_t capacity);

#endif
