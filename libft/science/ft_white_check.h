/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_WHITE_CHECK_H
#define FT_WHITE_CHECK_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"

#define FT_WHITE_CLIPPED_FROM_MEAN_DN 15900
#define FT_WHITE_CLIPPED_PIXELS_ALLOWED_PERCENT 1

int32_t ft_measure_brightest_white(const uint16_t* calibration_raw,
                                   uint32_t lines, uint32_t pixels,
                                   uint32_t brightest_white_dn[3],
                                   ft_err* error);

int32_t ft_check_white_clipped(const uint16_t* calibration_raw, uint32_t lines,
                               uint32_t pixels, bool* is_clipped,
                               ft_err* error);

#endif
