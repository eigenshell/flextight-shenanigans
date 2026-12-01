/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_NR_STREAM_H
#define FT_NR_STREAM_H

#include <stddef.h>
#include <stdint.h>

#define FT_NR_STREAM_REACH_ROWS 62
#define FT_NR_STREAM_BAND_ROWS 128

typedef int32_t ft_nr_stream_sink(void* context,
                                  const float* row_valid_during_the_call);

typedef struct ft_nr_stream {
  uint32_t width, height;
  double variance_slope_offset_rgb[6];
  double luma_threshold_sigmas, chroma_threshold_sigmas;
  float* held_rows;
  uint32_t first_held_row, held_row_count;
  float* band_with_reach;
  void* nr_scratch;
  uint32_t rows_given_out;
} ft_nr_stream;

size_t ft_get_nr_stream_bytes(uint32_t width);

void ft_begin_nr_stream(ft_nr_stream* stream, uint32_t width, uint32_t height,
                        const double variance_slope_offset_rgb[6],
                        double luma_threshold_sigmas,
                        double chroma_threshold_sigmas,
                        void* memory_kept_until_done);

int32_t ft_push_nr_stream_row(ft_nr_stream* stream, const float* row,
                              ft_nr_stream_sink* sink, void* context);

#endif
