/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_atrous.h"
#include "ft_nr.h"
#include "ft_nr_backend.h"

#define INVERSE_SQRT3 0.57735026918962576
#define INVERSE_SQRT2 0.70710678118654752
#define INVERSE_SQRT6 0.40824829046386302
#define STABILISED_NOISE_SIGMA 1

size_t ft_get_noise_reduction_scratch_bytes(uint32_t width, uint32_t height) {
  size_t opponent_planes_bytes = (size_t)3 * width * height * sizeof(float);
  return opponent_planes_bytes + ft_get_atrous_scratch_bytes(width, height);
}

static void split_opponent(double red, double green, double blue,
                           float* luminance, float* chroma1, float* chroma2,
                           size_t index) {
  luminance[index] = (float)((red + green + blue) * INVERSE_SQRT3);
  chroma1[index] = (float)((red - blue) * INVERSE_SQRT2);
  chroma2[index] = (float)((red - 2 * green + blue) * INVERSE_SQRT6);
}

static void join_opponent(const float* luminance, const float* chroma1,
                          const float* chroma2, size_t index,
                          double values[3]) {
  double y = luminance[index] * INVERSE_SQRT3;
  double c1 = chroma1[index] * INVERSE_SQRT2;
  double c2 = chroma2[index] * INVERSE_SQRT6;
  values[0] = y + c1 + c2;
  values[1] = y - 2 * c2;
  values[2] = y - c1 + c2;
}

static void stabilise_each_channel_through_work(float* pixels,
                                                size_t pixel_count,
                                                const double* profile,
                                                float* work) {
  for(uint32_t channel = 0; channel < 3; channel++) {
    for(size_t index = 0; index < pixel_count; index++) {
      work[index] = ft_zero_if_not_finite(pixels[3 * index + channel]);
    }
    ft_stabilise_variance(work, pixel_count, profile[2 * channel],
                          profile[2 * channel + 1], work);
    for(size_t index = 0; index < pixel_count; index++) {
      pixels[3 * index + channel] = work[index];
    }
  }
}

void ft_reduce_sensor_noise(float* rgb_in_place, uint32_t width,
                            uint32_t height,
                            const double variance_slope_offset_rgb[6],
                            double luma_threshold_sigmas,
                            double chroma_threshold_sigmas, void* scratch) {
  float* pixels = rgb_in_place;
  const double* profile = variance_slope_offset_rgb;
  double k = luma_threshold_sigmas;
  double k_chroma = chroma_threshold_sigmas;
  size_t pixel_count = (size_t)width * height;
  float* luminance = scratch;
  float* chroma1 = luminance + pixel_count;
  float* chroma2 = chroma1 + pixel_count;
  float* work = chroma2 + pixel_count;
  if(!(k > 0) && !(k_chroma > 0)) return;
  if(width < FT_ATROUS_MIN_SIDE || height < FT_ATROUS_MIN_SIDE) return;
  stabilise_each_channel_through_work(pixels, pixel_count, profile, work);
  for(size_t index = 0; index < pixel_count; index++) {
    split_opponent(pixels[3 * index], pixels[3 * index + 1],
                   pixels[3 * index + 2], luminance, chroma1, chroma2, index);
  }
  ft_shrink_atrous(luminance, width, height, luminance, k,
                   STABILISED_NOISE_SIGMA, work);
  ft_shrink_atrous(chroma1, width, height, chroma1, k_chroma,
                   STABILISED_NOISE_SIGMA, work);
  ft_shrink_atrous(chroma2, width, height, chroma2, k_chroma,
                   STABILISED_NOISE_SIGMA, work);
  for(size_t index = 0; index < pixel_count; index++) {
    double values[3];
    join_opponent(luminance, chroma1, chroma2, index, values);
    pixels[3 * index] = (float)values[0];
    pixels[3 * index + 1] = (float)values[1];
    pixels[3 * index + 2] = (float)values[2];
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    for(size_t index = 0; index < pixel_count; index++) {
      work[index] = pixels[3 * index + channel];
    }
    ft_unstabilise_variance(work, pixel_count, profile[2 * channel],
                            profile[2 * channel + 1], work);
    for(size_t index = 0; index < pixel_count; index++) {
      pixels[3 * index + channel] = work[index];
    }
  }
}

void ft_reduce_grain(float* rgb_in_place, uint32_t width, uint32_t height,
                     double luma_threshold_sigmas, void* scratch) {
  float* pixels = rgb_in_place;
  double k = luma_threshold_sigmas;
  size_t pixel_count = (size_t)width * height;
  float* luminance = scratch;
  float* chroma1 = luminance + pixel_count;
  float* chroma2 = chroma1 + pixel_count;
  float* work = chroma2 + pixel_count;
  if(!(k > 0) || width < FT_ATROUS_MIN_SIDE || height < FT_ATROUS_MIN_SIDE) {
    return;
  }
  double sigma = ft_measure_grain_sigma(pixels, width, height, luminance);
  for(size_t index = 0; index < pixel_count; index++) {
    split_opponent(ft_get_density_floored(pixels[3 * index]),
                   ft_get_density_floored(pixels[3 * index + 1]),
                   ft_get_density_floored(pixels[3 * index + 2]), luminance,
                   chroma1, chroma2, index);
  }
  ft_shrink_atrous(luminance, width, height, luminance, k, sigma, work);
  ft_shrink_atrous(chroma1, width, height, chroma1, 0.5 * k, sigma, work);
  ft_shrink_atrous(chroma2, width, height, chroma2, 0.5 * k, sigma, work);
  for(size_t index = 0; index < pixel_count; index++) {
    double values[3];
    join_opponent(luminance, chroma1, chroma2, index, values);
    for(uint32_t channel = 0; channel < 3; channel++) {
      pixels[3 * index + channel] = (float)pow(10, -values[channel]);
    }
  }
}
