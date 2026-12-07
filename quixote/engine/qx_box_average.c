/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_box_average.h"

#include <stdlib.h>
#include <string.h>

#include "ft_dng_stream.h"
#include "ft_endian.h"

#define DNG_SAMPLE_FULL_SCALE 65535.0f
#define RGB_CHANNELS 3

void qx_box_average_init(qx_box_average* boxes) {
  memset(boxes, 0, sizeof *boxes);
  ft_init_image(&boxes->image);
}

void qx_box_average_reset(qx_box_average* boxes) {
  ft_free_image(&boxes->image);
  ft_init_image(&boxes->image);
  free(boxes->row_sums);
  boxes->row_sums = NULL;
  boxes->box_row = 0;
  boxes->dng_rows_summed = boxes->dng_rows_in = 0;
}

void qx_box_average_free(qx_box_average* boxes) {
  qx_box_average_reset(boxes);
  free(boxes->box_column_of);
  free(boxes->dng_columns_per_box);
  qx_box_average_init(boxes);
}

int32_t qx_box_average_begin(qx_box_average* boxes, int64_t dng_rows,
                             int32_t dng_columns, int32_t box_columns,
                             int32_t box_rows, ft_err* error_or_null) {
  int32_t x;
  qx_box_average_init(boxes);
  boxes->dng_rows = dng_rows;
  boxes->dng_columns = dng_columns;
  boxes->box_columns = box_columns;
  boxes->box_rows = box_rows;
  boxes->box_column_of =
    malloc((size_t)dng_columns * sizeof *boxes->box_column_of);
  boxes->dng_columns_per_box =
    calloc((size_t)box_columns, sizeof *boxes->dng_columns_per_box);
  if(!boxes->box_column_of || !boxes->dng_columns_per_box) {
    qx_box_average_free(boxes);
    return ft_fail(error_or_null, "out of memory");
  }
  for(x = 0; x < dng_columns; x++) {
    boxes->box_column_of[x] = (int32_t)((int64_t)x * box_columns / dng_columns);
    boxes->dng_columns_per_box[boxes->box_column_of[x]]++;
  }
  return 0;
}

static void put_box_row_average(qx_box_average* boxes) {
  float* out = boxes->image.pixels +
               (size_t)boxes->box_row * boxes->box_columns * RGB_CHANNELS;
  double* sums = boxes->row_sums;
  int32_t x, k;
  for(x = 0; x < boxes->box_columns; x++)
    for(k = 0; k < RGB_CHANNELS; k++)
      out[x * RGB_CHANNELS + k] =
        (float)(sums[x * RGB_CHANNELS + k] / ((double)boxes->dng_rows_summed *
                                              boxes->dng_columns_per_box[x]));
  memset(sums, 0, (size_t)boxes->box_columns * RGB_CHANNELS * sizeof *sums);
  boxes->dng_rows_summed = 0;
}

int32_t qx_box_average_add_dng_rows(qx_box_average* boxes, const uint8_t* rows,
                                    size_t count, ft_err* error_or_null) {
  size_t row_bytes = (size_t)boxes->dng_columns * FT_DNG_STREAM_PIXEL_BYTES, i;
  ft_err image_error;
  int32_t x, k;
  if(!boxes->image.pixels) {
    boxes->row_sums = calloc((size_t)boxes->box_columns * RGB_CHANNELS,
                             sizeof *boxes->row_sums);
    if(!boxes->row_sums ||
       ft_allocate_image(&boxes->image, (uint32_t)boxes->box_columns,
                         (uint32_t)boxes->box_rows, &image_error))
      return ft_fail(error_or_null, "out of memory");
  }
  for(i = 0; i < count && boxes->dng_rows_in < boxes->dng_rows; i++) {
    const uint8_t* row = rows + i * row_bytes;
    int32_t at =
      (int32_t)(boxes->dng_rows_in * boxes->box_rows / boxes->dng_rows);
    if(boxes->dng_rows_summed && at != boxes->box_row)
      put_box_row_average(boxes);
    boxes->box_row = at;
    for(x = 0; x < boxes->dng_columns; x++) {
      double* sums =
        boxes->row_sums + (size_t)boxes->box_column_of[x] * RGB_CHANNELS;
      for(k = 0; k < RGB_CHANNELS; k++)
        sums[k] +=
          ft_read_little_endian16(row + 2 * ((size_t)x * RGB_CHANNELS + k)) /
          (double)DNG_SAMPLE_FULL_SCALE;
    }
    boxes->dng_rows_summed++;
    if(++boxes->dng_rows_in == boxes->dng_rows) put_box_row_average(boxes);
  }
  return 0;
}
