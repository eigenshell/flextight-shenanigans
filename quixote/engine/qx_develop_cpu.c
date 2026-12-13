/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_develop.h"

struct qx_develop {
  qx_develop_frame frame;
  float* printed_row;
  uint8_t* band_bytes;
};

qx_develop* qx_develop_open(const qx_develop_frame* frame, ft_err* error) {
  qx_develop* develop;
  if(qx_develop_refuse_a_frame_neither_side_can_develop(frame, error))
    return NULL;
  develop = calloc(1, sizeof *develop);
  if(!develop) return ft_fail(error, "out of memory"), NULL;
  develop->frame = *frame;
  develop->printed_row = malloc((size_t)frame->width * 3 * sizeof(float));
  develop->band_bytes = malloc((size_t)frame->width * 3 * QX_DEVELOP_BAND_ROWS);
  if(!develop->printed_row || !develop->band_bytes) {
    qx_develop_close(develop);
    return ft_fail(error, "out of memory"), NULL;
  }
  return develop;
}

static void sum_thumb_columns(const qx_develop_frame* frame, const float* row,
                              double* sums) {
  memset(sums, 0,
         (size_t)frame->thumb_width_or_0_without_thumbnail * 3 * sizeof *sums);
  for(uint32_t column = 0; column < frame->width; column++) {
    double* sum =
      sums + (size_t)frame->thumb_column_of_each_frame_column[column] * 3;
    for(uint32_t channel = 0; channel < 3; channel++)
      sum[channel] += row[(size_t)column * 3 + channel];
  }
}

int32_t qx_develop_band(qx_develop* develop, const float* rows,
                        uint32_t row_count, uint32_t first_row,
                        int16_t* coefficients, double* thumb_column_sums_by_row,
                        ft_err* error) {
  const qx_develop_frame* frame = &develop->frame;
  size_t row_values = (size_t)frame->width * 3;
  uint32_t block_rows =
    (row_count + FT_JPEG_BLOCK_SIDE - 1) / FT_JPEG_BLOCK_SIDE;
  if(row_count == 0 ||
     row_count > QX_DEVELOP_BAND_ROWS ||
     first_row % QX_DEVELOP_BAND_ROWS ||
     first_row >= frame->height ||
     row_count > frame->height - first_row)
    return ft_fail(error, "develop: rows %u+%u are not a band of the %u",
                   (unsigned)first_row, (unsigned)row_count,
                   (unsigned)frame->height);
  for(uint32_t y = 0; y < row_count; y++) {
    ft_apply_print(frame->print, rows + y * row_values, develop->printed_row,
                   frame->width);
    if(qx_develop_frame_has_thumbnail(frame))
      sum_thumb_columns(
        frame, develop->printed_row,
        thumb_column_sums_by_row +
          (size_t)y * frame->thumb_width_or_0_without_thumbnail * 3);
    ft_apply_output(frame->output, develop->printed_row, develop->printed_row,
                    frame->width);
    ft_quantise_output8(develop->printed_row,
                        develop->band_bytes + y * row_values, frame->width,
                        (size_t)(first_row + y) * frame->width);
  }
  for(uint32_t y = row_count; y < block_rows * FT_JPEG_BLOCK_SIDE; y++)
    memcpy(develop->band_bytes + y * row_values,
           develop->band_bytes + (row_count - 1) * row_values, row_values);
  ft_quantise_jpeg_blocks(develop->band_bytes, frame->width, block_rows,
                          frame->jpeg_tables, coefficients);
  return 0;
}

void qx_develop_close(qx_develop* develop) {
  if(!develop) return;
  free(develop->printed_row);
  free(develop->band_bytes);
  free(develop);
}
