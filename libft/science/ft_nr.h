/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_NR_H
#define FT_NR_H

#include <stddef.h>
#include <stdint.h>

#define FT_NR_MIN_OFFSET 1e-30

float ft_zero_if_not_finite(float value);

double ft_get_density_floored(float transmittance);

void ft_stabilise_variance(const float* linear_values, size_t count,
                           double slope, double offset, float* stabilised_out);

void ft_unstabilise_variance(const float* denoised_stabilised, size_t count,
                             double slope, double offset,
                             float* linear_values_out);

void ft_estimate_noise_profile(const float* rgb, uint32_t width,
                               uint32_t height,
                               double variance_slope_offset_rgb_out[6],
                               void* scratch);

double ft_measure_grain_sigma(const float* rgb_transmittance, uint32_t width,
                              uint32_t height, void* scratch);

void ft_reduce_grain(float* rgb_in_place, uint32_t width, uint32_t height,
                     double luma_threshold_sigmas, void* scratch);

#endif
