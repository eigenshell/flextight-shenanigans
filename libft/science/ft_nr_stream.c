/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_nr_stream.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_nr_backend.h"

#define HELD_ROWS_MOST (FT_NR_STREAM_BAND_ROWS + 2 * FT_NR_STREAM_REACH_ROWS)

static size_t get_buffer_bytes(uint32_t width) {
  return (size_t)HELD_ROWS_MOST * width * 3 * sizeof(float);
}

size_t ft_get_nr_stream_bytes(uint32_t width) {
  return 2 * get_buffer_bytes(width) +
         ft_get_noise_reduction_scratch_bytes(width, HELD_ROWS_MOST);
}

void ft_begin_nr_stream(ft_nr_stream* stream, uint32_t width, uint32_t height,
                        const double variance_slope_offset_rgb[6],
                        double luma_threshold_sigmas,
                        double chroma_threshold_sigmas,
                        void* memory_kept_until_done) {
  void* memory = memory_kept_until_done;
  memset(stream, 0, sizeof *stream);
  stream->width = width;
  stream->height = height;
  memcpy(stream->variance_slope_offset_rgb, variance_slope_offset_rgb,
         sizeof stream->variance_slope_offset_rgb);
  stream->luma_threshold_sigmas = luma_threshold_sigmas;
  stream->chroma_threshold_sigmas = chroma_threshold_sigmas;
  stream->held_rows = memory;
  stream->band_with_reach = (float*)((char*)memory + get_buffer_bytes(width));
  stream->nr_scratch = (char*)memory + 2 * get_buffer_bytes(width);
}

static uint32_t smaller(uint32_t a, uint32_t b) { return a < b ? a : b; }

static int32_t give_next_band_then_drop_rows_no_band_reads(
  ft_nr_stream* stream, uint32_t band_end_row, uint32_t read_end_row,
  ft_nr_stream_sink* sink, void* context) {
  size_t row_floats = (size_t)stream->width * 3;
  uint32_t read_first_row = stream->rows_given_out > FT_NR_STREAM_REACH_ROWS
                              ? stream->rows_given_out - FT_NR_STREAM_REACH_ROWS
                              : 0;
  memcpy(
    stream->band_with_reach,
    stream->held_rows + (read_first_row - stream->first_held_row) * row_floats,
    (size_t)(read_end_row - read_first_row) * row_floats * sizeof(float));
  ft_reduce_sensor_noise(
    stream->band_with_reach, stream->width, read_end_row - read_first_row,
    stream->variance_slope_offset_rgb, stream->luma_threshold_sigmas,
    stream->chroma_threshold_sigmas, stream->nr_scratch);
  for(uint32_t y = stream->rows_given_out; y < band_end_row; y++) {
    if(sink(context,
            stream->band_with_reach + (y - read_first_row) * row_floats) != 0) {
      return -1;
    }
  }
  stream->rows_given_out = band_end_row;
  uint32_t next_band_first_read_row = band_end_row > FT_NR_STREAM_REACH_ROWS
                                        ? band_end_row - FT_NR_STREAM_REACH_ROWS
                                        : 0;
  if(next_band_first_read_row > stream->first_held_row) {
    uint32_t dropped = next_band_first_read_row - stream->first_held_row;
    memmove(
      stream->held_rows, stream->held_rows + dropped * row_floats,
      (size_t)(stream->held_row_count - dropped) * row_floats * sizeof(float));
    stream->held_row_count -= dropped;
    stream->first_held_row = next_band_first_read_row;
  }
  return 0;
}

int32_t ft_push_nr_stream_row(ft_nr_stream* stream, const float* row,
                              ft_nr_stream_sink* sink, void* context) {
  size_t row_floats = (size_t)stream->width * 3;
  uint32_t in = stream->first_held_row + stream->held_row_count;
  if(in >= stream->height) return -1;
  memcpy(stream->held_rows + (size_t)stream->held_row_count * row_floats, row,
         row_floats * sizeof(float));
  stream->held_row_count++;
  in++;
  while(stream->rows_given_out < stream->height) {
    uint32_t band_end_row =
      smaller(stream->height, stream->rows_given_out + FT_NR_STREAM_BAND_ROWS);
    uint32_t read_end_row =
      smaller(stream->height, band_end_row + FT_NR_STREAM_REACH_ROWS);
    if(in < read_end_row) break;
    if(give_next_band_then_drop_rows_no_band_reads(
         stream, band_end_row, read_end_row, sink, context) != 0) {
      return -1;
    }
  }
  return 0;
}
