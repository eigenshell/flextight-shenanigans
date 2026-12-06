/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_STRIP_VIEW_H
#define QX_STRIP_VIEW_H

#include <stdint.h>

#include "ft_geom.h"

typedef struct qx_strip_view {
  const float* rows;
  int64_t row_count;
  int32_t pixels_per_line;
  const ft_axes* axes;
} qx_strip_view;

#endif
