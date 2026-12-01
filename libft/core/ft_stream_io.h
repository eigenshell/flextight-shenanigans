/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_STREAM_IO_H
#define FT_STREAM_IO_H

#include <stddef.h>
#include <stdio.h>

char* ft_read_whole_stream(FILE* file, size_t* length_bytes);

#endif
