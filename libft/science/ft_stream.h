/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_STREAM_H
#define FT_STREAM_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_develop.h"

typedef struct ft_stream ft_stream;

ft_stream* ft_open_stream(uint32_t pixels, const uint16_t* calibration_raw,
                          uint32_t calibration_lines,
                          const char* faul_pixs_dump_or_null,
                          size_t faul_pixs_dump_length_bytes,
                          const ft_develop_options* options_crop_ignored,
                          ft_err* error);

uint32_t ft_get_stream_row_spacing_lines(const ft_stream* stream);

int32_t ft_push_stream_line(ft_stream* stream, const uint16_t* raw,
                            float* output_when_ready, ft_err* error);

void ft_close_stream(ft_stream* stream_or_null);

#endif
