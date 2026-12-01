/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_resize.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#define PI 3.14159265358979323846
#define LANCZOS_LOBES_EACH_SIDE 3
#define EXTRA_TAPS_FOR_THE_ENDS_AND_ROUNDING 2

static double get_lanczos(double x) {
  if(x < 0) x = -x;
  if(x < 1e-9) return 1;
  if(x >= LANCZOS_LOBES_EACH_SIDE) return 0;
  double angle = PI * x;
  return LANCZOS_LOBES_EACH_SIDE *
         sin(angle) *
         sin(angle / LANCZOS_LOBES_EACH_SIDE) /
         (angle * angle);
}

void ft_get_resized_size(uint32_t width, uint32_t height,
                         double downscale_up_to_1, uint32_t* output_width_out,
                         uint32_t* output_height_out) {
  double scale = downscale_up_to_1;
  double scaled_width = floor(width * scale + 0.5);
  double scaled_height = floor(height * scale + 0.5);
  *output_width_out = scaled_width < 1 ? 1 : (uint32_t)scaled_width;
  *output_height_out = scaled_height < 1 ? 1 : (uint32_t)scaled_height;
}

typedef struct axis_filter {
  uint32_t taps_per_output;
  double* weights_by_output;
  double* weight_sum_per_output;
  int64_t* first_input_per_output;
  uint32_t* tap_count_per_output;
} axis_filter;

static uint32_t get_most_taps(uint32_t input_count, uint32_t output_count) {
  double scale = (double)output_count / input_count;
  return (uint32_t)ceil(2 * LANCZOS_LOBES_EACH_SIDE / scale) +
         EXTRA_TAPS_FOR_THE_ENDS_AND_ROUNDING;
}

static size_t round_up_to_whole_doubles(size_t bytes) {
  return (bytes + sizeof(double) - 1) / sizeof(double) * sizeof(double);
}

static size_t get_filter_bytes(uint32_t input_count, uint32_t output_count) {
  size_t taps = get_most_taps(input_count, output_count);
  return round_up_to_whole_doubles(output_count * (taps * sizeof(double) +
                                                   sizeof(double) +
                                                   sizeof(int64_t) +
                                                   sizeof(uint32_t)));
}

static size_t get_horizontal_pass_bytes(uint32_t height,
                                        uint32_t output_width) {
  return round_up_to_whole_doubles(
    (size_t)height * output_width * 3 * sizeof(float));
}

size_t ft_get_resize_scratch_bytes(uint32_t width, uint32_t height,
                                   uint32_t output_width,
                                   uint32_t output_height) {
  return get_horizontal_pass_bytes(height, output_width) +
         get_filter_bytes(width, output_width) +
         get_filter_bytes(height, output_height);
}

static void* make_filter_returning_the_memory_past_it(uint32_t input_count,
                                                      uint32_t output_count,
                                                      void* memory,
                                                      axis_filter* axis) {
  double downscale = (double)output_count / input_count;
  double radius = LANCZOS_LOBES_EACH_SIDE / downscale;
  axis->taps_per_output = get_most_taps(input_count, output_count);
  axis->weights_by_output = memory;
  axis->weight_sum_per_output =
    axis->weights_by_output + (size_t)output_count * axis->taps_per_output;
  axis->first_input_per_output =
    (int64_t*)(axis->weight_sum_per_output + output_count);
  axis->tap_count_per_output =
    (uint32_t*)(axis->first_input_per_output + output_count);
  for(uint32_t index = 0; index < output_count; index++) {
    double centre_input_pixel = (index + 0.5) / downscale - 0.5;
    int64_t first = (int64_t)ceil(centre_input_pixel - radius);
    int64_t last = (int64_t)floor(centre_input_pixel + radius);
    if(first < 0) first = 0;
    if(last > (int64_t)input_count - 1) last = input_count - 1;
    double* weights =
      axis->weights_by_output + (size_t)index * axis->taps_per_output;
    double weight_sum = 0;
    uint32_t count = 0;
    for(int64_t input = first; input <= last; input++) {
      weights[count] = get_lanczos((input - centre_input_pixel) * downscale);
      weight_sum += weights[count];
      count++;
    }
    if(weight_sum == 0) weight_sum = 1;
    axis->weight_sum_per_output[index] = weight_sum;
    axis->first_input_per_output[index] = first;
    axis->tap_count_per_output[index] = count;
  }
  return (char*)memory + get_filter_bytes(input_count, output_count);
}

static void sample_rgb_along_stride(const float* source, size_t stride_floats,
                                    const axis_filter* axis,
                                    uint32_t output_index, float out[3]) {
  uint32_t index = output_index;
  const double* weights =
    axis->weights_by_output + (size_t)index * axis->taps_per_output;
  const float* pixel =
    source + (size_t)axis->first_input_per_output[index] * stride_floats;
  double sums[3] = {0, 0, 0};
  for(uint32_t tap = 0; tap < axis->tap_count_per_output[index]; tap++) {
    sums[0] += weights[tap] * pixel[0];
    sums[1] += weights[tap] * pixel[1];
    sums[2] += weights[tap] * pixel[2];
    pixel += stride_floats;
  }
  double weight_sum = axis->weight_sum_per_output[index];
  out[0] = (float)(sums[0] / weight_sum);
  out[1] = (float)(sums[1] / weight_sum);
  out[2] = (float)(sums[2] / weight_sum);
}

static void resize_rows(const float* input, uint32_t width, uint32_t height,
                        uint32_t output_width, const axis_filter* across,
                        float* rows) {
  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t x = 0; x < output_width; x++) {
      sample_rgb_along_stride(input + (size_t)y * width * 3, 3, across, x,
                              rows + ((size_t)y * output_width + x) * 3);
    }
  }
}

static void resize_columns(const float* rows, uint32_t output_width,
                           uint32_t output_height, const axis_filter* down,
                           float* output) {
  for(uint32_t x = 0; x < output_width; x++) {
    for(uint32_t y = 0; y < output_height; y++) {
      sample_rgb_along_stride(rows + (size_t)x * 3, (size_t)output_width * 3,
                              down, y,
                              output + ((size_t)y * output_width + x) * 3);
    }
  }
}

int32_t ft_resize(const float* input_rgb, uint32_t width, uint32_t height,
                  float* output_rgb, uint32_t output_width,
                  uint32_t output_height, void* scratch_8_byte_aligned,
                  ft_err* error) {
  void* scratch = scratch_8_byte_aligned;
  if(width < 1 || height < 1 || output_width < 1 || output_height < 1) {
    return ft_fail(error, "resize: empty image");
  }
  if(output_width > width || output_height > height) {
    return ft_fail(error, "resize: %ux%u -> %ux%u would upscale",
                   (unsigned)width, (unsigned)height, (unsigned)output_width,
                   (unsigned)output_height);
  }
  if(output_width == width && output_height == height) {
    memmove(output_rgb, input_rgb,
            (size_t)width * height * 3 * sizeof *output_rgb);
    return 0;
  }
  float* rows = scratch;
  void* filters =
    (char*)scratch + get_horizontal_pass_bytes(height, output_width);
  axis_filter across;
  axis_filter down;
  filters = make_filter_returning_the_memory_past_it(width, output_width,
                                                     filters, &across);
  make_filter_returning_the_memory_past_it(height, output_height, filters,
                                           &down);
  resize_rows(input_rgb, width, height, output_width, &across, rows);
  resize_columns(rows, output_width, output_height, &down, output_rgb);
  return 0;
}
