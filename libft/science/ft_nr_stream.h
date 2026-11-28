/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The sensor noise reduction (ft_nr.h) over a frame's rows as they come:
 * the JPEG a window's scan makes as its lines arrive, and the one made
 * again from a DNG. Rows go in in order and come out in order, the same
 * pixels as ft_reduce_sensor_noise over the whole frame.
 *
 * The a-trous shrink reads FT_NR_STREAM_REACH rows each way (the B3
 * kernel's 2 x 2^j rows at scales 0..4: 2 + 4 + 8 + 16 + 32), so the
 * frame runs in bands of FT_NR_STREAM_BAND_ROWS rows, each reduced with
 * the reach of the frame's rows around it (fewer at the frame's ends,
 * where the mirror is the frame's own) and its own rows given out. A row
 * out lags the rows in by up to a band and the reach; the frame's last
 * row in gives out the rest.
 *
 * Pure C99 (no I/O, no allocation): the caller provides
 * ft_get_nr_stream_bytes(width) bytes. */
#ifndef FT_NR_STREAM_H
#define FT_NR_STREAM_H

#include <stddef.h>
#include <stdint.h>

/* the rows the a-trous shrink reads each way */
#define FT_NR_STREAM_REACH 62
/* the rows a band gives out */
#define FT_NR_STREAM_BAND_ROWS 128

/* Takes one row out (width x 3 floats, valid during the call). 0, or -1
 * to stop (ft_push_nr_stream_row returns it). */
typedef int32_t ft_nr_stream_sink(void* context, const float* row);

typedef struct ft_nr_stream {
  /* the frame: pixels per row, rows */
  uint32_t width, height;
  /* ft_reduce_sensor_noise's profile and thresholds */
  double profile[6];
  double k, k_chroma;
  /* the frame's rows first .. first + held - 1, as they came */
  float* rows;
  uint32_t first, held;
  /* one band with its reach, reduced there */
  float* band;
  /* ft_reduce_sensor_noise's scratch */
  void* scratch;
  /* the rows given out */
  uint32_t given;
} ft_nr_stream;

/* The memory a stream over rows of width pixels needs, in bytes. */
size_t ft_get_nr_stream_bytes(uint32_t width);

/* A stream over a width x height frame (ft_reduce_sensor_noise's
 * profile, k and k_chroma) in memory (ft_get_nr_stream_bytes(width)
 * bytes, the caller's until the stream is done). */
void ft_begin_nr_stream(ft_nr_stream* stream, uint32_t width, uint32_t height,
                        const double profile[6], double k, double k_chroma,
                        void* memory);

/* The frame's next row in (width x 3 transmittance); each row that is
 * ready out to sink, in order. 0, or -1: sink stopped, or a row past the
 * frame's height. */
int32_t ft_push_nr_stream_row(ft_nr_stream* stream, const float* row,
                              ft_nr_stream_sink* sink, void* context);

#endif
