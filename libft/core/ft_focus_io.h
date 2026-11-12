/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The focus curve file (focus.txt) through a stream (ft_focus_io.c): for
 * the command line tools, not the browser. ft_focus_text.h has the
 * buffer version. */
#ifndef FT_FOCUS_IO_H
#define FT_FOCUS_IO_H

#include <stdint.h>
#include <stdio.h>

#include "ft.h"
#include "ft_focus.h"

/* The same as ft_parse_lens, reading the whole stream. */
int32_t ft_read_lens(ft_lens* lens, FILE* file, ft_err* error);

/* Write lens to a stream in the focus.txt format. Returns 0, or -1 on a
 * write error. */
int32_t ft_write_lens(const ft_lens* lens, FILE* file);

#endif
