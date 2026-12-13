/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_OUTPUT_H
#define FT_OUTPUT_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

typedef enum ft_space {
  FT_SPACE_SRGB,
  FT_SPACE_DISPLAY_P3,
  FT_SPACE_ADOBE_RGB,
  FT_SPACE_REC2020
} ft_space;

typedef enum ft_gamut { FT_GAMUT_SOFT, FT_GAMUT_CLIP } ft_gamut;

#define FT_OUTPUT_KNEE_SHARE_OF_BOUNDARY 0.8f
#define FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS 128
#define FT_OUTPUT_BOUNDARY_HUE_STEPS 256
#define FT_OUTPUT_SQRT_INDEXED_CURVE_ENTRIES 16384
#define FT_OUTPUT_GREY_MAX_CHROMA 1e-5

const char* ft_describe_space(ft_space space);

void ft_get_space_primaries(ft_space space, double xy_red_green_blue_white[8]);

void ft_compute_rgb_to_xyz(const double xy_red_green_blue_white[8],
                           double matrix[9]);

int32_t ft_invert_matrix3(const double matrix[9], double inverse[9]);

double ft_encode_space(ft_space space, double value);
double ft_decode_space(ft_space space, double value);

void ft_convert_xyz_to_oklab(const double xyz_d65[3], double lab[3]);
void ft_convert_oklab_to_xyz(const double lab[3], double xyz_d65[3]);

typedef struct ft_output ft_output;

ft_output* ft_new_output(void);

void ft_free_output(ft_output* output);

typedef struct ft_output_tables {
  uint32_t is_soft_gamut;
  uint32_t is_clip_only;
  const float* linear_rec2020_to_linear_target;
  const double* target_linear_to_xyz;
  const double* xyz_to_target_linear;
  const float* target_max_chroma;
  const float* rec2020_max_chroma;
  const float* curve_by_sqrt_value;
} ft_output_tables;

void ft_borrow_output_tables(const ft_output* output, ft_output_tables* tables);

int32_t ft_compile_output(ft_space space, ft_gamut gamut, ft_output* output,
                          ft_err* error);

void ft_apply_output(const ft_output* output, const float* linear_rec2020,
                     float* encoded_target, size_t pixel_count);

void ft_map_output_gamut(const ft_output* output, float linear_target_rgb[3]);

void ft_quantise_output8(const float* encoded, uint8_t* bytes,
                         size_t pixel_count, size_t first_pixel_in_image);

#endif
