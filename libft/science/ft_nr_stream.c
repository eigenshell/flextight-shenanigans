/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_nr_stream.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_nr.h"

/* the rows a stream holds: a band and its reach each way */
#define HELD_ROWS_MOST (FT_NR_STREAM_BAND_ROWS + 2 * FT_NR_STREAM_REACH)

static size_t get_buffer_bytes(uint32_t width) {
  return (size_t)HELD_ROWS_MOST * width * 3 * sizeof(float);
}

size_t ft_get_nr_stream_bytes(uint32_t width) {
  return 2 * get_buffer_bytes(width) +
         ft_get_noise_reduction_scratch_bytes(width, HELD_ROWS_MOST);
}

void ft_begin_nr_stream(ft_nr_stream* stream, uint32_t width, uint32_t height,
                        const double profile[6], double k, double k_chroma,
                        void* memory) {
  memset(stream, 0, sizeof *stream);
  stream->width = width;
  stream->height = height;
  memcpy(stream->profile, profile, sizeof stream->profile);
  stream->k = k;
  stream->k_chroma = k_chroma;
  stream->rows = memory;
  stream->band = (float*)((char*)memory + get_buffer_bytes(width));
  stream->scratch = (char*)memory + 2 * get_buffer_bytes(width);
}

static uint32_t smaller(uint32_t a, uint32_t b) { return a < b ? a : b; }

/* the next band reduced and given out: rows given .. end - 1, read with
 * rows low .. need - 1 around them; then the rows no band reads again
 * dropped. 0, or -1: sink stopped */
static int32_t give_band(ft_nr_stream* stream, uint32_t end, uint32_t need,
                         ft_nr_stream_sink* sink, void* context) {
  size_t row_floats = (size_t)stream->width * 3;
  uint32_t low =
    stream->given > FT_NR_STREAM_REACH ? stream->given - FT_NR_STREAM_REACH : 0;
  memcpy(stream->band, stream->rows + (low - stream->first) * row_floats,
         (size_t)(need - low) * row_floats * sizeof(float));
  ft_reduce_sensor_noise(stream->band, stream->width, need - low,
                         stream->profile, stream->k, stream->k_chroma,
                         stream->scratch);
  for(uint32_t y = stream->given; y < end; y++) {
    if(sink(context, stream->band + (y - low) * row_floats) != 0) return -1;
  }
  stream->given = end;
  /* the next band reads from end - reach on */
  uint32_t keep = end > FT_NR_STREAM_REACH ? end - FT_NR_STREAM_REACH : 0;
  if(keep > stream->first) {
    uint32_t dropped = keep - stream->first;
    memmove(stream->rows, stream->rows + dropped * row_floats,
            (size_t)(stream->held - dropped) * row_floats * sizeof(float));
    stream->held -= dropped;
    stream->first = keep;
  }
  return 0;
}

int32_t ft_push_nr_stream_row(ft_nr_stream* stream, const float* row,
                              ft_nr_stream_sink* sink, void* context) {
  size_t row_floats = (size_t)stream->width * 3;
  uint32_t in = stream->first + stream->held;
  if(in >= stream->height) return -1;
  memcpy(stream->rows + (size_t)stream->held * row_floats, row,
         row_floats * sizeof(float));
  stream->held++;
  in++;
  while(stream->given < stream->height) {
    uint32_t end =
      smaller(stream->height, stream->given + FT_NR_STREAM_BAND_ROWS);
    uint32_t need = smaller(stream->height, end + FT_NR_STREAM_REACH);
    if(in < need) break;
    if(give_band(stream, end, need, sink, context) != 0) return -1;
  }
  return 0;
}
