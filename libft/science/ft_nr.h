/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_NR_H
#define FT_NR_H

#include <stddef.h>
#include <stdint.h>

#define FT_NR_MIN_OFFSET 1e-30

float ft_zero_if_not_finite(float value);

void ft_stabilise_variance(const float* linear_values, size_t count,
                           double slope, double offset, float* stabilised_out);

void ft_unstabilise_variance(const float* denoised_stabilised, size_t count,
                             double slope, double offset,
                             float* linear_values_out);

#endif
