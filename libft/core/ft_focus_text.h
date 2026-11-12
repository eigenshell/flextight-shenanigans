/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The focus curve file (focus.txt) from text in memory (ft_focus_text.c):
 * for the command line tools and the browser, not the scanner.
 * ft_focus_io.h reads it from a stream. */
#ifndef FT_FOCUS_TEXT_H
#define FT_FOCUS_TEXT_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"

/* Read focus.txt: "key = number" lines for film, w, fl and p; '#'
 * comments; any number of "correct = <scale> <offset>" lines, scales
 * ascending.
 *
 * text         the file's contents
 * text_length  its length in bytes
 *
 * Returns 0 and fills *lens, or -1 with error filled and *lens
 * untouched. */
int32_t ft_parse_lens(ft_lens* lens, const char* text, size_t text_length,
                      ft_err* error);

#endif
