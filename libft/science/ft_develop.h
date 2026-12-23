/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DEVELOP_H
#define FT_DEVELOP_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_faulty_pixels.h"
#include "ft_image.h"

typedef struct ft_develop_options {
  int32_t window_first_pixel;
  int32_t bin;
  int32_t crop_across_start_px;
  int32_t crop_along_start_line;
  int32_t crop_across_width_px;
  int32_t crop_along_height_lines;
} ft_develop_options;

int32_t ft_repair_defects(float* transmittance_in_place, uint32_t lines,
                          uint32_t pixels, const char* faul_pixs_dump_or_null,
                          size_t faul_pixs_dump_length_bytes,
                          int32_t window_first_pixel, int32_t bin,
                          ft_err* error);

int32_t ft_crop_and_orient(const float* transmittance, uint32_t lines,
                           uint32_t pixels, const ft_develop_options* options,
                           ft_image* image_turned_out, ft_err* error);

float* ft_develop_transmittance_before_crop(
  const uint16_t* raw, uint32_t lines, uint32_t pixels,
  const uint16_t* calibration_raw, uint32_t calibration_lines,
  const char* faul_pixs_dump_or_null, size_t faul_pixs_dump_length_bytes,
  const ft_develop_options* options, uint32_t* aligned_lines_out,
  ft_err* error);

#endif
