/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_BOX_AVERAGE_H
#define QX_BOX_AVERAGE_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"

typedef struct qx_box_average {
  int64_t dng_rows;
  int32_t dng_columns;
  int32_t box_columns;
  int32_t box_rows;
  int32_t* box_column_of;
  int32_t* dng_columns_per_box;
  ft_image image;
  double* row_sums;
  int32_t box_row;
  int64_t dng_rows_summed;
  int64_t dng_rows_in;
} qx_box_average;

void qx_box_average_init(qx_box_average* boxes);

int32_t qx_box_average_begin(qx_box_average* boxes, int64_t dng_rows,
                             int32_t dng_columns, int32_t box_columns,
                             int32_t box_rows, ft_err* error_or_null);

int32_t qx_box_average_add_dng_rows(qx_box_average* boxes, const uint8_t* rows,
                                    size_t count, ft_err* error_or_null);

void qx_box_average_reset(qx_box_average* boxes);

void qx_box_average_free(qx_box_average* boxes);

#endif
