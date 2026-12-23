/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_NOISE_MODEL_H
#define FT_NOISE_MODEL_H

#include <stdint.h>

#include "ft.h"

#define FT_NOISE_MIN_DARK_LINES 50
#define FT_NOISE_MIN_WHITE_LINES 20
#define FT_NOISE_MAX_CALIBRATION_LINES 1024

typedef enum ft_calibration_line {
  FT_CALIBRATION_DARK = 0,
  FT_CALIBRATION_WHITE = 1,
  FT_CALIBRATION_NEITHER = 2
} ft_calibration_line;

void ft_classify_calibration_lines(const uint16_t* calibration_raw,
                                   uint32_t lines, uint32_t pixels,
                                   float* scratch_one_per_line,
                                   uint8_t* line_classes_out);

typedef enum ft_noise_result {
  FT_NOISE_OK = 0,
  FT_NOISE_CLAMPED = 1,
  FT_NOISE_NONE = -1
} ft_noise_result;

ft_noise_result ft_measure_noise_profile(const uint16_t* calibration_raw,
                                         uint32_t lines, uint32_t pixels,
                                         double variance_slope_offset_rgb[6],
                                         ft_err* error);

#endif
