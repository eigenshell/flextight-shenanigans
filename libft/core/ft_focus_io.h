/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The focus curve file (focus.txt) through a stream (ft_focus_io.c): for
 * the command line tools, not the browser. ft_focus_text.h has the
 * buffer version. */
#ifndef FT_FOCUS_IO_H
#define FT_FOCUS_IO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "ft.h"
#include "ft_focus.h"

/* All of a stream, to its end or a read error (ferror tells), in a
 * malloc'd buffer the caller frees; *length receives its bytes (no NUL
 * added). NULL when memory runs out. */
char* ft_read_whole_stream(FILE* file, size_t* length);

/* The same as ft_parse_lens, reading the whole stream. */
int32_t ft_read_lens(ft_lens* lens, FILE* file, ft_err* error);

#endif
