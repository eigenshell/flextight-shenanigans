/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_sharpen.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BLUR_MAX_HALF_WIDTH_PX 3
#define REC2020_LUMINANCE_RED 0.2627
#define REC2020_LUMINANCE_GREEN 0.6780
#define REC2020_LUMINANCE_BLUE 0.0593
#define MIN_SHARPENED_LIGHTNESS 1e-6f

size_t ft_get_sharpen_scratch_bytes(uint32_t width, uint32_t height) {
  size_t lightness_and_blur_planes = (size_t)2 * width * height;
  size_t one_row = width;
  return (lightness_and_blur_planes + one_row) * sizeof(float);
}

static uint32_t mirror_into_range_without_repeating_the_edge(int64_t index,
                                                             uint32_t count) {
  while(index < 0 || index >= count) {
    if(index < 0) {
      index = -index;
    } else {
      index = 2 * (int64_t)count - 2 - index;
    }
  }
  return (uint32_t)index;
}

static int32_t make_gaussian_kernel_summing_to_1(
  double scale, float kernel[2 * BLUR_MAX_HALF_WIDTH_PX + 1]) {
  double extra = 1 / scale - 1 < 1 ? 1 / scale - 1 : 1;
  double radius = 0.5 + 0.3 * extra;
  int32_t half_width = (int32_t)ceil(3 * radius);
  double kernel_sum = 0;
  for(int32_t tap = -half_width; tap <= half_width; tap++) {
    kernel[tap + half_width] = (float)exp(-0.5 * tap * tap / (radius * radius));
    kernel_sum += kernel[tap + half_width];
  }
  for(int32_t tap = 0; tap <= 2 * half_width; tap++) {
    kernel[tap] = (float)(kernel[tap] / kernel_sum);
  }
  return half_width;
}

static void set_perceptual_lightness_cube_root_of_luminance(const float* pixels,
                                                            size_t pixel_count,
                                                            float* lightness) {
  for(size_t index = 0; index < pixel_count; index++) {
    double luminance = REC2020_LUMINANCE_RED * pixels[3 * index] +
                       REC2020_LUMINANCE_GREEN * pixels[3 * index + 1] +
                       REC2020_LUMINANCE_BLUE * pixels[3 * index + 2];
    lightness[index] = (float)cbrt(luminance);
  }
}

static void blur_columns(const float* lightness, uint32_t width,
                         uint32_t height, const float* kernel,
                         int32_t half_width, float* blurred) {
  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t x = 0; x < width; x++) {
      float value = 0;
      for(int32_t tap = -half_width; tap <= half_width; tap++) {
        value += kernel[tap + half_width] *
                 lightness[(size_t)mirror_into_range_without_repeating_the_edge(
                             (int64_t)y + tap, height) *
                             width +
                           x];
      }
      blurred[(size_t)y * width + x] = value;
    }
  }
}

static void blur_rows_in_place(float* blurred, uint32_t width, uint32_t height,
                               const float* kernel, int32_t half_width,
                               float* row) {
  for(uint32_t y = 0; y < height; y++) {
    float* blurred_row = blurred + (size_t)y * width;
    memcpy(row, blurred_row, (size_t)width * sizeof *row);
    for(uint32_t x = 0; x < width; x++) {
      float value = 0;
      for(int32_t tap = -half_width; tap <= half_width; tap++) {
        value += kernel[tap + half_width] *
                 row[mirror_into_range_without_repeating_the_edge(
                   (int64_t)x + tap, width)];
      }
      blurred_row[x] = value;
    }
  }
}

static float soft_threshold_keeping_grain(float detail) {
  if(detail > FT_SHARPEN_SOFT_THRESHOLD_LIGHTNESS) {
    return detail - (float)FT_SHARPEN_SOFT_THRESHOLD_LIGHTNESS;
  }
  if(detail < -FT_SHARPEN_SOFT_THRESHOLD_LIGHTNESS) {
    return detail + (float)FT_SHARPEN_SOFT_THRESHOLD_LIGHTNESS;
  }
  return 0.f;
}

static void get_3x3_range(const float* lightness, uint32_t width,
                          uint32_t height, uint32_t x, uint32_t y,
                          float* lowest, float* highest) {
  for(int32_t dy = -1; dy <= 1; dy++) {
    for(int32_t dx = -1; dx <= 1; dx++) {
      float value =
        lightness[(size_t)mirror_into_range_without_repeating_the_edge(
                    (int64_t)y + dy, height) *
                    width +
                  mirror_into_range_without_repeating_the_edge((int64_t)x + dx,
                                                               width)];
      if(value < *lowest) *lowest = value;
      if(value > *highest) *highest = value;
    }
  }
}

void ft_sharpen(float* rgb_in_place, uint32_t width, uint32_t height,
                double amount, double resize_scale_up_to_1, void* scratch) {
  float* pixels = rgb_in_place;
  double scale = resize_scale_up_to_1;
  if(!(amount > 0) || width < 1 || height < 1) return;
  size_t pixel_count = (size_t)width * height;
  float* lightness = scratch;
  float* blurred = lightness + pixel_count;
  float* row = blurred + pixel_count;
  if(!(scale > 0) || scale > 1) scale = 1;

  float kernel[2 * BLUR_MAX_HALF_WIDTH_PX + 1];
  int32_t half_width = make_gaussian_kernel_summing_to_1(scale, kernel);

  for(size_t index = 0; index < 3 * pixel_count; index++) {
    if(isfinite(pixels[index]) == false) pixels[index] = 0;
  }
  set_perceptual_lightness_cube_root_of_luminance(pixels, pixel_count,
                                                  lightness);
  blur_columns(lightness, width, height, kernel, half_width, blurred);
  blur_rows_in_place(blurred, width, height, kernel, half_width, row);

  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t x = 0; x < width; x++) {
      size_t at = (size_t)y * width + x;
      float light = lightness[at];
      if(!(light > MIN_SHARPENED_LIGHTNESS)) continue;
      float detail = soft_threshold_keeping_grain(light - blurred[at]);
      if(detail == 0) continue;
      float lowest = light;
      float highest = light;
      get_3x3_range(lightness, width, height, x, y, &lowest, &highest);
      float sharpened = light + (float)amount * detail;
      float margin = (float)FT_SHARPEN_CLAMP_RANGE_SHARE * (highest - lowest);
      if(sharpened > highest + margin) sharpened = highest + margin;
      if(sharpened < lowest - margin) sharpened = lowest - margin;
      if(sharpened < 0) sharpened = 0;
      float luminance_ratio = sharpened / light;
      luminance_ratio = luminance_ratio * luminance_ratio * luminance_ratio;
      pixels[3 * at] *= luminance_ratio;
      pixels[3 * at + 1] *= luminance_ratio;
      pixels[3 * at + 2] *= luminance_ratio;
    }
  }
}
