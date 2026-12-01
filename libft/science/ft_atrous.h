/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_ATROUS_H
#define FT_ATROUS_H

#include <stddef.h>
#include <stdint.h>

#define FT_ATROUS_SCALES 5
#define FT_ATROUS_MIN_SIDE 33

extern const double FT_ATROUS_NOISE_STD[FT_ATROUS_SCALES];
extern const double FT_ATROUS_DEFAULT_WEIGHTS[FT_ATROUS_SCALES];

size_t ft_get_atrous_scratch_bytes(uint32_t width, uint32_t height);

void ft_smooth_atrous(const float* input, uint32_t width, uint32_t height,
                      uint32_t scale, float* output_not_aliasing_input,
                      float* row_scratch_of_width);

void ft_shrink_atrous(const float* input, uint32_t width, uint32_t height,
                      float* output_may_be_input, double threshold_sigmas,
                      double noise_sigma, void* scratch);

#endif
