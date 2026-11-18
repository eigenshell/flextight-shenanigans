/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_check.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* the mean squared Haar detail of plane (width x height) */
static double detail_energy(const float* plane, uint32_t width,
                            uint32_t height) {
  double sum = 0;
  uint64_t count = 0;
  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t x = 0; x + 1 < width; x += 2) {
      double d =
        (plane[(size_t)y * width + x] - plane[(size_t)y * width + x + 1]) / 2.0;
      sum += d * d;
      count++;
    }
  }
  for(uint32_t y = 0; y + 1 < height; y += 2) {
    for(uint32_t x = 0; x < width; x++) {
      double d =
        (plane[(size_t)y * width + x] - plane[(size_t)(y + 1) * width + x]) /
        2.0;
      sum += d * d;
      count++;
    }
  }
  return count > 0 ? sum / (double)count : 0;
}

/* plane (width x height) halved into out: each 2 x 2 block's mean */
static void halve(const float* plane, uint32_t width, uint32_t height,
                  float* out) {
  uint32_t half_width = width / 2, half_height = height / 2;
  for(uint32_t y = 0; y < half_height; y++) {
    const float* top = plane + (size_t)2 * y * width;
    const float* bottom = top + width;
    for(uint32_t x = 0; x < half_width; x++) {
      out[(size_t)y * half_width + x] =
        (top[2 * x] + top[2 * x + 1] + bottom[2 * x] + bottom[2 * x + 1]) / 4;
    }
  }
}

double ft_measure_band_ratio(const float* plane, uint32_t width,
                             uint32_t height) {
  if(width < 8 || height < 8) return NAN;
  uint32_t w2 = width / 2, h2 = height / 2, w4 = w2 / 2, h4 = h2 / 2;
  float* half = malloc((size_t)w2 * h2 * sizeof *half);
  float* quarter = malloc((size_t)w4 * h4 * sizeof *quarter);
  double ratio = NAN;
  if(half != NULL && quarter != NULL) {
    halve(plane, width, height, half);
    halve(half, w2, h2, quarter);
    double high = detail_energy(plane, width, height);
    double middle = detail_energy(quarter, w4, h4);
    if(middle > 0) ratio = high / middle;
  }
  free(half);
  free(quarter);
  return ratio;
}

bool ft_is_focus_soft(double value, double reference, double threshold) {
  if(!isfinite(value) || !isfinite(reference) || !(reference > 0)) {
    return false;
  }
  return value < threshold * reference;
}
