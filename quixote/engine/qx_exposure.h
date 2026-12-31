/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_EXPOSURE_H
#define QX_EXPOSURE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_dmax_cal.h"
#include "ft_plan.h"
#include "ft_scan_request.h"

typedef struct qx_slowed_white {
  const char* strip;
  uint32_t window_ppi;
  double line_stretch;
  uint32_t brightest_dn[3];
} qx_slowed_white;

int64_t qx_get_window_ppi(const ft_crop_request* request);

uint32_t qx_get_window_pixels_per_line(const ft_crop_request* request);

uint32_t qx_get_window_exposure_x100(const ft_crop_request* request,
                                     bool prefers_speed_over_dmax);

uint32_t qx_shorten_until_the_white_fits(uint32_t exposure_x100,
                                         uint32_t window_ppi,
                                         const ft_lens* lens,
                                         const ft_clipping_white* white,
                                         const char* strip);

bool qx_learn_clipping_white(ft_dmax_table* table, const ft_lens* lens,
                             const qx_slowed_white* slowed);

#endif
