/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_nr.h"

#include <math.h>

void ft_stabilise_variance(const float* linear_values, size_t count,
                           double slope, double offset, float* stabilised_out) {
  if(offset < FT_NR_MIN_OFFSET) offset = FT_NR_MIN_OFFSET;
  for(size_t index = 0; index < count; index++) {
    double value = linear_values[index];
    if(slope > 0) {
      double inside = slope * value + 0.375 * slope * slope + offset;
      stabilised_out[index] =
        (float)(2 / slope * sqrt(inside > 0 ? inside : 0));
    } else {
      stabilised_out[index] = (float)(value / sqrt(offset));
    }
  }
}

void ft_unstabilise_variance(const float* denoised_stabilised, size_t count,
                             double slope, double offset,
                             float* linear_values_out) {
  const double sqrt_three_halves = sqrt(1.5);
  const double z_of_zero_without_read_noise = 2 * sqrt(0.375);
  if(offset < FT_NR_MIN_OFFSET) offset = FT_NR_MIN_OFFSET;
  if(!(slope > 0)) {
    for(size_t index = 0; index < count; index++) {
      linear_values_out[index] =
        (float)(denoised_stabilised[index] * sqrt(offset));
    }
    return;
  }
  double normalised_read_variance = offset / (slope * slope);
  for(size_t index = 0; index < count; index++) {
    double z = denoised_stabilised[index];
    double expected = 0;
    if(z > z_of_zero_without_read_noise) {
      const double c = sqrt_three_halves;
      double r = 1 / z;
      expected = 0.25 * z * z +
                 0.25 * c * r -
                 1.375 * r * r +
                 0.625 * c * r * r * r -
                 0.125 -
                 normalised_read_variance;
      if(expected < 0) expected = 0;
    }
    linear_values_out[index] = (float)(expected * slope);
  }
}

float ft_zero_if_not_finite(float value) {
  return isfinite(value) ? value : 0.f;
}
