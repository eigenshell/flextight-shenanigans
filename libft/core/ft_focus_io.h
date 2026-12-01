/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUS_IO_H
#define FT_FOCUS_IO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "ft.h"
#include "ft_focus.h"

char* ft_read_whole_stream(FILE* file, size_t* length_bytes);

int32_t ft_read_lens(ft_lens* lens, FILE* file, ft_err* error);

#endif
