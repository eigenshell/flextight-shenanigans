/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PLAN_H
#define FT_PLAN_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"

#define FT_FIRMWARE_FULL_LINE_PIXELS_PER_SECOND 84000.0
#define FT_SCAN_HOLD_SETTLE_MOVE_SECONDS 10.0
#define FT_CALIBRATION_LINES 250
#define FT_EXPOSURE_STOCK_X100 100
#define FT_EXPOSURE_MAX_MEASURED_LINEAR_X100 225

uint32_t ft_find_bins_for_ppi(double ppi, double scale_ceiling_ppi,
                              uint32_t bins_largest_first[6]);

bool ft_is_bin_usable(double ppi, uint32_t bin, double scale_ceiling_ppi);

double ft_estimate_relative_light(const ft_lens* lens, double scale_ppi);

double ft_estimate_line_seconds(double line_count, uint32_t bin);

double ft_estimate_scan_seconds(double ppi, uint32_t bin,
                                double length_along_strip_mm);

double ft_estimate_stretched_scan_seconds(double ppi, uint32_t bin,
                                          double length_along_strip_mm,
                                          uint32_t line_stretch_x10000);

#endif
