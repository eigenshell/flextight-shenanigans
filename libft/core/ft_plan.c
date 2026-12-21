/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_plan.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_geom.h"
#include "ft_line_period.h"

#define MM_PER_INCH 25.4
#define SCALE_COMPARISON_SLACK 1e-6
#define LOWEST_PPI_6300_OVER_BIN_12 525
#define LIGHT_MODEL_REFERENCE_SCALE_PPI 6300.0

uint32_t ft_find_bins_for_ppi(double ppi, double scale_ceiling_ppi,
                              uint32_t bins_largest_first[6]) {
  static const uint32_t ALL_BINS[] = {12, 6, 4, 3, 2, 1};
  if(isfinite(ppi) == false || ppi < LOWEST_PPI_6300_OVER_BIN_12) return 0;
  uint32_t count = 0;
  for(size_t index = 0; index < sizeof ALL_BINS / sizeof ALL_BINS[0]; index++) {
    double scale_ppi = ppi * ALL_BINS[index];
    if(scale_ppi >= FT_CURVE_TRUSTED_MIN_SCALE_PPI - SCALE_COMPARISON_SLACK &&
       scale_ppi <= scale_ceiling_ppi + SCALE_COMPARISON_SLACK) {
      bins_largest_first[count] = ALL_BINS[index];
      count++;
    }
  }
  return count;
}

bool ft_is_bin_usable(double ppi, uint32_t bin, double scale_ceiling_ppi) {
  uint32_t bins[6];
  uint32_t count = ft_find_bins_for_ppi(ppi, scale_ceiling_ppi, bins);
  for(uint32_t index = 0; index < count; index++) {
    if(bins[index] == bin) return true;
  }
  return false;
}

static double magnification(const ft_lens* lens, double scale_ppi) {
  return lens->pixel_pitch_inches * scale_ppi;
}

double ft_estimate_relative_light(const ft_lens* lens, double scale_ppi) {
  double ratio = (1 + magnification(lens, LIGHT_MODEL_REFERENCE_SCALE_PPI)) /
                 (1 + magnification(lens, scale_ppi));
  return ratio * ratio;
}

double ft_estimate_line_seconds(double line_count, uint32_t bin) {
  double full_line_pixels_whatever_window = FT_CCD_PIXELS_READ / (double)bin;
  return line_count *
         full_line_pixels_whatever_window /
         FT_FIRMWARE_FULL_LINE_PIXELS_PER_SECOND;
}

double ft_estimate_stretched_scan_seconds(double ppi, uint32_t bin,
                                          double length_along_strip_mm,
                                          uint32_t line_stretch_x10000) {
  double scan_lines = length_along_strip_mm / MM_PER_INCH * ppi;
  double stock_line_seconds =
    ft_estimate_line_seconds(scan_lines + FT_CALIBRATION_LINES, bin);
  return FT_SCAN_HOLD_SETTLE_MOVE_SECONDS +
         stock_line_seconds *
           line_stretch_x10000 /
           (double)FT_LINE_PERIOD_STRETCH_ONE_X10000;
}

double ft_estimate_scan_seconds(double ppi, uint32_t bin,
                                double length_along_strip_mm) {
  return ft_estimate_stretched_scan_seconds(ppi, bin, length_along_strip_mm,
                                            FT_LINE_PERIOD_STRETCH_ONE_X10000);
}
