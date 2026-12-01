/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DEVELOP_H
#define FT_DEVELOP_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"

#define FT_DEFECT_MAP_ENTRIES_MAX 64

#define FT_DEFECT_RED 1
#define FT_DEFECT_GREEN 2
#define FT_DEFECT_BLUE 4
#define FT_DEFECT_ALL 7

typedef struct ft_defects {
  uint32_t count;
  int32_t ccd_pixel[FT_DEFECT_MAP_ENTRIES_MAX];
  uint8_t channel_bits[FT_DEFECT_MAP_ENTRIES_MAX];
} ft_defects;

int32_t ft_parse_defects(const char* text, size_t text_length_bytes,
                         ft_defects* defects_out, ft_err* error);

typedef struct ft_develop_options {
  int32_t window_first_pixel;
  int32_t bin;
  int32_t crop_across_start_px;
  int32_t crop_along_start_line;
  int32_t crop_across_width_px;
  int32_t crop_along_height_lines;
  const ft_defects* user_defects_or_null;
} ft_develop_options;

int32_t ft_check_defects(const char* faul_pixs_dump_or_null,
                         size_t faul_pixs_dump_length_bytes,
                         const ft_defects* user_defects_or_null, ft_err* error);

int32_t ft_repair_defects(float* transmittance_in_place, uint32_t lines,
                          uint32_t pixels, const char* faul_pixs_dump_or_null,
                          size_t faul_pixs_dump_length_bytes,
                          const ft_defects* user_defects_or_null,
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
