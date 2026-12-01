/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_CALIB_H
#define FT_CALIB_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define FT_FAULTY_PIXELS_PER_CHANNEL_MAX 64

typedef struct ft_faulty_pixels {
  int32_t ccd_pixels[3][FT_FAULTY_PIXELS_PER_CHANNEL_MAX];
  uint32_t count_per_channel[3];
} ft_faulty_pixels;

#define FT_CALIBRATION_LEVEL_TOLERANCE_SHARE_OF_RANGE 0.02

int32_t ft_split_calibration(const uint16_t* calibration_raw, uint32_t lines,
                             uint32_t pixels, float* dark_reference_out,
                             float* white_reference_out, ft_err* error);

int32_t ft_measure_neighbour_difference_noise(
  const uint16_t* calibration, uint32_t lines, uint32_t pixels,
  uint32_t rgb_channel, const float* split_dark_reference,
  const float* split_white_reference, float* dark_pair_variances,
  float* white_pair_variances, ft_err* error);

void ft_apply_flat_field(const uint16_t* raw, uint32_t lines, uint32_t pixels,
                         const float* dark_reference,
                         const float* white_reference,
                         float* transmittance_out);

uint32_t ft_parse_faulty_pixels(const char* faul_pixs_text,
                                size_t text_length_bytes,
                                ft_faulty_pixels* faulty_out);

int32_t ft_repair_faulty_pixels(float* transmittance_in_place, uint32_t lines,
                                uint32_t pixels, const ft_faulty_pixels* faulty,
                                int32_t window_first_output_pixel,
                                uint32_t bin);

uint32_t ft_align_rgb_rows(float* transmittance, uint32_t lines,
                           uint32_t pixels, uint32_t row_spacing_lines);

#endif
