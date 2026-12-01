/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DNG_H
#define FT_DNG_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"

#define FT_DNG_DESCRIPTION_BYTES 512

typedef struct ft_dng_header {
  uint32_t columns, rows;
  uint32_t row_bytes;
  uint64_t data_offset;
  double ppi;
  uint16_t orientation;
  char description[FT_DNG_DESCRIPTION_BYTES];
  bool has_noise_profile;
  double noise_profile_slope_offset_rgb[6];
} ft_dng_header;

uint16_t ft_quantise_dng_sample(float value);

int32_t ft_parse_dng(const uint8_t* bytes, size_t length,
                     ft_image* initialised_image, ft_err* error);

int32_t ft_parse_dng_header(const uint8_t* file_start, size_t file_start_length,
                            uint64_t file_length, ft_dng_header* header,
                            ft_err* error);

#endif
