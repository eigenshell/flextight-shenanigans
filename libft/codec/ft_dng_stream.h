/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DNG_STREAM_H
#define FT_DNG_STREAM_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"

#define FT_DNG_STREAM_FIXED_MAX 2048
#define FT_DNG_STREAM_DESCRIPTION_MAX 512
#define FT_DNG_STREAM_PIXEL_BYTES 6
#define FT_DNG_STREAM_SOFTWARE "flextight-shenanigans sancho"
#define FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES 5

typedef struct ft_dng_stream_info {
  uint32_t width, height;
  uint32_t ppi;
  const char* description_or_empty;
  const char* date_time_exif_or_empty;
  uint16_t orientation;
  const double* noise_profile_or_null;
} ft_dng_stream_info;

typedef struct ft_dng_stream {
  uint8_t fixed_header[FT_DNG_STREAM_FIXED_MAX];
  uint32_t fixed_header_length;
  uint32_t row_bytes, rows_per_strip, strip_count, height;
  uint32_t strip_offsets_array_at, strip_byte_counts_array_at, first_row_at;
} ft_dng_stream;

int32_t ft_dng_stream_init(ft_dng_stream* dng, const ft_dng_stream_info* info,
                           ft_err* error);

uint32_t ft_dng_stream_header_length(const ft_dng_stream* dng);

void ft_dng_stream_read_header(const ft_dng_stream* dng, uint64_t offset,
                               uint8_t* out, uint32_t length);

void ft_dng_stream_read_row(const uint16_t* row_samples_host_order,
                            uint64_t offset_in_row, uint8_t* out,
                            uint32_t length);

#endif
