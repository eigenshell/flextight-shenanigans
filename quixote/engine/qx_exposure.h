/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_EXPOSURE_H
#define QX_EXPOSURE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_scan_request.h"

int64_t qx_get_window_ppi(const ft_crop_request* request);

uint32_t qx_get_window_pixels_per_line(const ft_crop_request* request);

uint32_t qx_get_window_exposure_x100(const ft_crop_request* request,
                                     bool prefers_speed_over_dmax);

#endif
