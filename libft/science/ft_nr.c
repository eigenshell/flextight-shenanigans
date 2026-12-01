/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_nr.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_atrous.h"
#include "ft_stats.h"

#define NOISE_BLOCK_PIXELS 32
#define INVERSE_SQRT3 0.57735026918962576
#define INVERSE_SQRT2 0.70710678118654752
#define INVERSE_SQRT6 0.40824829046386302
#define MAD_TO_SIGMA_DIVISOR 0.6745
#define MIN_GRAIN_TRANSMITTANCE 1e-5
#define STABILISED_NOISE_SIGMA 1

size_t ft_get_noise_reduction_scratch_bytes(uint32_t width, uint32_t height) {
  size_t opponent_planes_bytes = (size_t)3 * width * height * sizeof(float);
  return opponent_planes_bytes + ft_get_atrous_scratch_bytes(width, height);
}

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

static int64_t get_flattest_quarter_block_count(int64_t block_count) {
  return block_count < 4 ? block_count : block_count / 4;
}

static double measure_noise_sigma_on_the_flattest_blocks(const float* plane,
                                                         uint32_t width,
                                                         uint32_t height,
                                                         void* scratch) {
  size_t pixel_count = (size_t)width * height;
  float* smooth1 = scratch;
  float* smooth2 = smooth1 + pixel_count;
  float* smooth3 = smooth2 + pixel_count;
  float* energies = smooth3 + pixel_count;
  uint32_t blocks_across = width / NOISE_BLOCK_PIXELS;
  uint32_t blocks_down = height / NOISE_BLOCK_PIXELS;
  int64_t block_count = (int64_t)blocks_across * blocks_down;
  if(width < FT_ATROUS_MIN_SIDE ||
     height < FT_ATROUS_MIN_SIDE ||
     block_count < 1) {
    return 0;
  }
  /* c1, c2, c3; the rows of energies serve as the smoothing row buffer */
  ft_smooth_atrous(plane, width, height, 0, smooth1, energies);
  ft_smooth_atrous(smooth1, width, height, 1, smooth2, energies);
  ft_smooth_atrous(smooth2, width, height, 2, smooth3, energies);
  float* energies_for_the_cut = energies + block_count;
  for(int64_t block = 0; block < block_count; block++) {
    uint32_t block_x = (uint32_t)(block % blocks_across);
    uint32_t block_y = (uint32_t)(block / blocks_across);
    double energy = 0;
    for(uint32_t y = block_y * NOISE_BLOCK_PIXELS;
        y < (block_y + 1) * NOISE_BLOCK_PIXELS; y++) {
      for(uint32_t x = block_x * NOISE_BLOCK_PIXELS;
          x < (block_x + 1) * NOISE_BLOCK_PIXELS; x++) {
        size_t at = (size_t)y * width + x;
        double detail = (double)smooth2[at] - smooth3[at];
        energy += detail * detail;
      }
    }
    energies[block] = (float)energy;
    energies_for_the_cut[block] = (float)energy;
  }
  int64_t kept_blocks = get_flattest_quarter_block_count(block_count);
  float cut =
    ft_select_kth_float(energies_for_the_cut, block_count, kept_blocks - 1);
  /* |the finest scale| of the kept blocks into smooth3 (no longer
   * needed) */
  int64_t sample_count = 0;
  for(int64_t block = 0;
      block < block_count &&
      sample_count < kept_blocks * NOISE_BLOCK_PIXELS * NOISE_BLOCK_PIXELS;
      block++) {
    if(energies[block] > cut) continue;
    uint32_t block_x = (uint32_t)(block % blocks_across);
    uint32_t block_y = (uint32_t)(block / blocks_across);
    for(uint32_t y = block_y * NOISE_BLOCK_PIXELS;
        y < (block_y + 1) * NOISE_BLOCK_PIXELS; y++) {
      for(uint32_t x = block_x * NOISE_BLOCK_PIXELS;
          x < (block_x + 1) * NOISE_BLOCK_PIXELS; x++) {
        size_t at = (size_t)y * width + x;
        smooth3[sample_count] = fabsf(plane[at] - smooth1[at]);
        sample_count++;
      }
    }
  }
  return ft_select_kth_float(smooth3, sample_count, sample_count / 2) /
         MAD_TO_SIGMA_DIVISOR /
         FT_ATROUS_NOISE_STD[0];
}

static float zero_if_not_finite(float value) {
  return isfinite(value) ? value : 0.f;
}

void ft_estimate_noise_profile(const float* rgb, uint32_t width,
                               uint32_t height,
                               double variance_slope_offset_rgb_out[6],
                               void* scratch) {
  size_t pixel_count = (size_t)width * height;
  float* plane = scratch;
  for(uint32_t channel = 0; channel < 3; channel++) {
    for(size_t index = 0; index < pixel_count; index++) {
      plane[index] = zero_if_not_finite(rgb[3 * index + channel]);
    }
    double sigma = measure_noise_sigma_on_the_flattest_blocks(
      plane, width, height, plane + pixel_count);
    variance_slope_offset_rgb_out[2 * channel] = 0;
    variance_slope_offset_rgb_out[2 * channel + 1] = sigma * sigma;
  }
}

static double get_density_floored(float transmittance) {
  double value = zero_if_not_finite(transmittance);
  return -log10(value > MIN_GRAIN_TRANSMITTANCE ? value
                                                : MIN_GRAIN_TRANSMITTANCE);
}

double ft_measure_grain_sigma(const float* rgb_transmittance, uint32_t width,
                              uint32_t height, void* scratch) {
  const float* pixels = rgb_transmittance;
  size_t pixel_count = (size_t)width * height;
  float* luminance = scratch;
  for(size_t index = 0; index < pixel_count; index++) {
    luminance[index] = (float)((get_density_floored(pixels[3 * index]) +
                                get_density_floored(pixels[3 * index + 1]) +
                                get_density_floored(pixels[3 * index + 2])) *
                               INVERSE_SQRT3);
  }
  return measure_noise_sigma_on_the_flattest_blocks(luminance, width, height,
                                                    luminance + pixel_count);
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
      work[index] = zero_if_not_finite(pixels[3 * index + channel]);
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
    split_opponent(get_density_floored(pixels[3 * index]),
                   get_density_floored(pixels[3 * index + 1]),
                   get_density_floored(pixels[3 * index + 2]), luminance,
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
