/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_atrous.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/* sqrt(sum((a_j - a_{j+1})^2)) over the 2-D equivalent filters a_j of
 * c_j: the exact per-scale std for unit white noise */
const double FT_ATROUS_NOISE_STD[FT_ATROUS_SCALES] = {
  0.890796, 0.200664, 0.085508, 0.041217, 0.020425};
const double FT_ATROUS_DEFAULT_WEIGHTS[FT_ATROUS_SCALES] = {1.0, 0.8, 0.5, 0.25,
                                                            0.1};

/* the B3 spline kernel [1 4 6 4 1] / 16 */
static const float B3[5] = {1.f / 16, 4.f / 16, 6.f / 16, 4.f / 16, 1.f / 16};

/* Mirror without repeating the edge sample. One reflection is enough for
 * |index| < count + count - 1 (count >= FT_ATROUS_MIN_SIDE covers the
 * hole 16 x 2). */
static uint32_t reflect(int64_t index, uint32_t count) {
  if(index < 0) return (uint32_t)-index;
  if(index >= count) return (uint32_t)(2 * (int64_t)count - 2 - index);
  return (uint32_t)index;
}

/* NaN and inf count as 0 */
static float clean(float value) { return isfinite(value) ? value : 0.f; }

size_t ft_get_atrous_scratch_bytes(uint32_t width, uint32_t height) {
  /* two planes and one row */
  return ((size_t)2 * height * width + width) * sizeof(float);
}

void ft_smooth_atrous(const float* input, uint32_t width, uint32_t height,
                      uint32_t scale, float* output, float* row) {
  /* the distance between taps: 2^scale */
  int64_t spacing = (int64_t)1 << scale;
  /* vertical input -> output, then horizontal in place through row */
  for(uint32_t y = 0; y < height; y++) {
    const float* rows[5];
    float* target = output + (size_t)y * width;
    for(int64_t tap = 0; tap < 5; tap++) {
      rows[tap] =
        input + (size_t)reflect(y + (tap - 2) * spacing, height) * width;
    }
    for(uint32_t x = 0; x < width; x++) {
      target[x] = B3[0] * rows[0][x] +
                  B3[1] * rows[1][x] +
                  B3[2] * rows[2][x] +
                  B3[3] * rows[3][x] +
                  B3[4] * rows[4][x];
    }
  }
  for(uint32_t y = 0; y < height; y++) {
    float* target = output + (size_t)y * width;
    memcpy(row, target, (size_t)width * sizeof *row);
    for(uint32_t x = 0; x < width; x++) {
      target[x] = B3[0] * row[reflect(x - 2 * spacing, width)] +
                  B3[1] * row[reflect(x - spacing, width)] +
                  B3[2] * row[x] +
                  B3[3] * row[reflect(x + spacing, width)] +
                  B3[4] * row[reflect(x + 2 * spacing, width)];
    }
  }
}

/* soft threshold: shrink towards 0 by threshold, 0 inside it */
static float shrink(float detail, float threshold) {
  if(detail > threshold) return detail - threshold;
  if(detail < -threshold) return detail + threshold;
  return 0.f;
}

void ft_shrink_atrous(const float* input, uint32_t width, uint32_t height,
                      float* output, double k, double sigma, void* scratch) {
  size_t pixel_count = (size_t)width * height;
  if(width < FT_ATROUS_MIN_SIDE || height < FT_ATROUS_MIN_SIDE) {
    for(size_t index = 0; index < pixel_count; index++) {
      output[index] = clean(input[index]);
    }
    return;
  }
  /* current is c_j, smoothed receives c_{j+1}; they swap each scale */
  float* current = scratch;
  float* smoothed = current + pixel_count;
  float* row = smoothed + pixel_count;
  /* the input is copied first, so output may equal input */
  for(size_t index = 0; index < pixel_count; index++) {
    current[index] = clean(input[index]);
  }
  memset(output, 0, pixel_count * sizeof *output);
  for(uint32_t scale = 0; scale < FT_ATROUS_SCALES; scale++) {
    float threshold = (float)(k *
                              sigma *
                              FT_ATROUS_NOISE_STD[scale] *
                              FT_ATROUS_DEFAULT_WEIGHTS[scale]);
    ft_smooth_atrous(current, width, height, scale, smoothed, row);
    /* the detail w_j = c_j - c_{j+1}, shrunk, added up */
    for(size_t index = 0; index < pixel_count; index++) {
      output[index] += shrink(current[index] - smoothed[index], threshold);
    }
    float* swap = current;
    current = smoothed;
    smoothed = swap;
  }
  /* plus the last smooth plane, c_5 */
  for(size_t index = 0; index < pixel_count; index++) {
    output[index] += current[index];
  }
}
