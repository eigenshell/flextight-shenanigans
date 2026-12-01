/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_OUTPUT_PRIVATE_H
#define FT_OUTPUT_PRIVATE_H

#include "ft_output.h"

struct ft_output {
  ft_space space;
  ft_gamut gamut;
  float linear_rec2020_to_linear_target[9];
  double target_linear_to_xyz[9];
  double xyz_to_target_linear[9];
  float target_max_chroma[FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS + 1]
                         [FT_OUTPUT_BOUNDARY_HUE_STEPS + 1];
  float rec2020_max_chroma[FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS + 1]
                          [FT_OUTPUT_BOUNDARY_HUE_STEPS + 1];
  float curve_by_sqrt_value[FT_OUTPUT_SQRT_INDEXED_CURVE_ENTRIES];
};

#endif
