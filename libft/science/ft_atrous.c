/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_atrous.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

const double FT_ATROUS_NOISE_STD[FT_ATROUS_SCALES] = {
  0.890796, 0.200664, 0.085508, 0.041217, 0.020425};
const double FT_ATROUS_DEFAULT_WEIGHTS[FT_ATROUS_SCALES] = {1.0, 0.8, 0.5, 0.25,
                                                            0.1};

static const float B3[5] = {1.f / 16, 4.f / 16, 6.f / 16, 4.f / 16, 1.f / 16};

static uint32_t mirror_once_without_repeating_the_edge(int64_t index,
                                                       uint32_t count) {
  if(index < 0) return (uint32_t)-index;
  if(index >= count) return (uint32_t)(2 * (int64_t)count - 2 - index);
  return (uint32_t)index;
}

static float zero_if_not_finite(float value) {
  return isfinite(value) ? value : 0.f;
}

size_t ft_get_atrous_scratch_bytes(uint32_t width, uint32_t height) {
  size_t two_planes = (size_t)2 * height * width;
  size_t one_row = width;
  return (two_planes + one_row) * sizeof(float);
}

static void smooth_columns(const float* input, uint32_t width, uint32_t height,
                           int64_t tap_spacing, float* output) {
  for(uint32_t y = 0; y < height; y++) {
    const float* rows[5];
    float* target = output + (size_t)y * width;
    for(int64_t tap = 0; tap < 5; tap++) {
      rows[tap] = input + (size_t)mirror_once_without_repeating_the_edge(
                            y + (tap - 2) * tap_spacing, height) *
                            width;
    }
    for(uint32_t x = 0; x < width; x++) {
      target[x] = B3[0] * rows[0][x] +
                  B3[1] * rows[1][x] +
                  B3[2] * rows[2][x] +
                  B3[3] * rows[3][x] +
                  B3[4] * rows[4][x];
    }
  }
}

static void smooth_rows_in_place(float* output, uint32_t width, uint32_t height,
                                 int64_t tap_spacing, float* row) {
  for(uint32_t y = 0; y < height; y++) {
    float* target = output + (size_t)y * width;
    memcpy(row, target, (size_t)width * sizeof *row);
    for(uint32_t x = 0; x < width; x++) {
      target[x] =
        B3[0] * row[mirror_once_without_repeating_the_edge(x - 2 * tap_spacing,
                                                           width)] +
        B3[1] *
          row[mirror_once_without_repeating_the_edge(x - tap_spacing, width)] +
        B3[2] * row[x] +
        B3[3] *
          row[mirror_once_without_repeating_the_edge(x + tap_spacing, width)] +
        B3[4] * row[mirror_once_without_repeating_the_edge(x + 2 * tap_spacing,
                                                           width)];
    }
  }
}

void ft_smooth_atrous(const float* input, uint32_t width, uint32_t height,
                      uint32_t scale, float* output_not_aliasing_input,
                      float* row_scratch_of_width) {
  int64_t tap_spacing = (int64_t)1 << scale;
  smooth_columns(input, width, height, tap_spacing, output_not_aliasing_input);
  smooth_rows_in_place(output_not_aliasing_input, width, height, tap_spacing,
                       row_scratch_of_width);
}

static float soft_threshold(float detail, float threshold) {
  if(detail > threshold) return detail - threshold;
  if(detail < -threshold) return detail + threshold;
  return 0.f;
}

void ft_shrink_atrous(const float* input, uint32_t width, uint32_t height,
                      float* output_may_be_input, double threshold_sigmas,
                      double noise_sigma, void* scratch) {
  float* output = output_may_be_input;
  size_t pixel_count = (size_t)width * height;
  if(width < FT_ATROUS_MIN_SIDE || height < FT_ATROUS_MIN_SIDE) {
    for(size_t index = 0; index < pixel_count; index++) {
      output[index] = zero_if_not_finite(input[index]);
    }
    return;
  }
  float* current = scratch;
  float* smoothed = current + pixel_count;
  float* row = smoothed + pixel_count;
  for(size_t index = 0; index < pixel_count; index++) {
    current[index] = zero_if_not_finite(input[index]);
  }
  memset(output, 0, pixel_count * sizeof *output);
  for(uint32_t scale = 0; scale < FT_ATROUS_SCALES; scale++) {
    float threshold = (float)(threshold_sigmas *
                              noise_sigma *
                              FT_ATROUS_NOISE_STD[scale] *
                              FT_ATROUS_DEFAULT_WEIGHTS[scale]);
    ft_smooth_atrous(current, width, height, scale, smoothed, row);
    for(size_t index = 0; index < pixel_count; index++) {
      output[index] +=
        soft_threshold(current[index] - smoothed[index], threshold);
    }
    float* swap = current;
    current = smoothed;
    smoothed = swap;
  }
  for(size_t index = 0; index < pixel_count; index++) {
    output[index] += current[index];
  }
}
