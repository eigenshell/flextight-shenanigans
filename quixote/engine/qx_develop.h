/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_DEVELOP_H
#define QX_DEVELOP_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_jpeg_blocks.h"
#include "ft_nr_stream.h"
#include "ft_output.h"
#include "ft_print.h"

#define QX_DEVELOP_BAND_ROWS 128
#define QX_DEVELOP_STATIC_ASSERT(condition, name) \
  typedef char name[(condition) ? 1 : -1]
QX_DEVELOP_STATIC_ASSERT(QX_DEVELOP_BAND_ROWS == FT_NR_STREAM_BAND_ROWS &&
                           QX_DEVELOP_BAND_ROWS ==
                             FT_JPEG_BAND_BLOCK_ROWS * FT_JPEG_BLOCK_SIDE,
                         qx_develop_band_is_the_nr_and_jpeg_band);

static inline size_t qx_develop_band_int16_coefficient_count(
  uint32_t frame_width_px) {
  return (size_t)(frame_width_px + FT_JPEG_BLOCK_SIDE - 1) /
         FT_JPEG_BLOCK_SIDE *
         FT_JPEG_BAND_BLOCK_ROWS *
         FT_JPEG_COMPONENTS *
         FT_JPEG_BLOCK_COEFFICIENTS;
}

typedef struct qx_develop qx_develop;

typedef struct qx_develop_frame {
  const ft_print_render* print;
  const ft_output* output;
  const ft_jpeg_block_tables* jpeg_tables;
  uint32_t width, height;
  uint32_t thumb_width_or_0_without_thumbnail;
  const uint32_t* thumb_column_of_each_frame_column;
} qx_develop_frame;

static inline int qx_develop_frame_has_thumbnail(
  const qx_develop_frame* frame) {
  return frame->thumb_width_or_0_without_thumbnail != 0;
}

#define QX_DEVELOP_THUMB_COLUMN_MAP_REFUSAL                               \
  "develop: each thumbnail column takes a run of frame columns, left to " \
  "right inside the thumbnail"

static inline int qx_develop_thumb_column_map_is_valid(
  const qx_develop_frame* frame) {
  uint32_t previous_thumb_column = 0;
  if(!frame->thumb_column_of_each_frame_column) return 0;
  for(uint32_t column = 0; column < frame->width; column++) {
    uint32_t thumb_column = frame->thumb_column_of_each_frame_column[column];
    if(thumb_column < previous_thumb_column ||
       thumb_column >= frame->thumb_width_or_0_without_thumbnail)
      return 0;
    previous_thumb_column = thumb_column;
  }
  return 1;
}

static inline int32_t qx_develop_refuse_a_frame_neither_side_can_develop(
  const qx_develop_frame* frame, ft_err* error) {
  if(frame->width == 0 || frame->height == 0)
    return ft_fail(error, "develop: a frame has rows and columns");
  if(qx_develop_frame_has_thumbnail(frame) &&
     !qx_develop_thumb_column_map_is_valid(frame))
    return ft_fail(error, "%s", QX_DEVELOP_THUMB_COLUMN_MAP_REFUSAL);
  return 0;
}

qx_develop* qx_develop_open(
  const qx_develop_frame* frame_whose_pointers_outlive_the_develop,
  ft_err* error);

int32_t qx_develop_band(
  qx_develop* develop, const float* noise_reduced_linear_transmittance_rows,
  uint32_t row_count_at_most_a_band, uint32_t first_row_on_a_band_boundary,
  int16_t* coefficients_of_whole_block_rows_bottom_row_repeated,
  double* printed_linear_rec2020_sums_by_row_then_thumb_column, ft_err* error);

void qx_develop_close(qx_develop* develop);

#endif
