/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_resize.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#define PI 3.14159265358979323846
/* Lanczos-3: three lobes each side */
#define LOBES 3

/* the Lanczos kernel: sinc(x) sinc(x / LOBES), 0 past LOBES */
static double get_lanczos(double x) {
  if(x < 0) x = -x;
  if(x < 1e-9) return 1;
  if(x >= LOBES) return 0;
  double angle = PI * x;
  return LOBES * sin(angle) * sin(angle / LOBES) / (angle * angle);
}

void ft_get_resized_size(uint32_t width, uint32_t height, double scale,
                         uint32_t* output_width, uint32_t* output_height) {
  double scaled_width = floor(width * scale + 0.5);
  double scaled_height = floor(height * scale + 0.5);
  *output_width = scaled_width < 1 ? 1 : (uint32_t)scaled_width;
  *output_height = scaled_height < 1 ? 1 : (uint32_t)scaled_height;
}

/* The filter of one axis: each output sample's first input, its tap
 * count, its weights (taps doubles from weights + index * taps) and
 * their sum. Worked out once per axis, not per pixel: the same doubles
 * as computing them in the loop. */
typedef struct filter {
  uint32_t taps;
  double* weights;
  double* weight_sums;
  int64_t* firsts;
  uint32_t* counts;
} filter;

/* the most inputs one output sample reads: the support 2 LOBES / scale,
 * plus one for the ends and one for rounding */
static uint32_t get_most_taps(uint32_t input_count, uint32_t output_count) {
  double scale = (double)output_count / input_count;
  return (uint32_t)ceil(2 * LOBES / scale) + 2;
}

/* bytes rounded up to whole doubles: each block starts 8-byte aligned */
static size_t round_to_doubles(size_t bytes) {
  return (bytes + sizeof(double) - 1) / sizeof(double) * sizeof(double);
}

static size_t get_filter_bytes(uint32_t input_count, uint32_t output_count) {
  size_t taps = get_most_taps(input_count, output_count);
  return round_to_doubles(output_count * (taps * sizeof(double) +
                                          sizeof(double) +
                                          sizeof(int64_t) +
                                          sizeof(uint32_t)));
}

size_t ft_get_resize_scratch_bytes(uint32_t width, uint32_t height,
                                   uint32_t output_width,
                                   uint32_t output_height) {
  /* the horizontal pass's result: height rows of output_width pixels;
   * then both axes' filters */
  return round_to_doubles((size_t)height * output_width * 3 * sizeof(float)) +
         get_filter_bytes(width, output_width) +
         get_filter_bytes(height, output_height);
}

/* The filter of input_count -> output_count at memory (get_filter_bytes
 * of it, 8-byte aligned); returns the memory past it. */
static void* make_filter(uint32_t input_count, uint32_t output_count,
                         void* memory, filter* axis) {
  /* <= 1 */
  double scale = (double)output_count / input_count;
  double radius = LOBES / scale;
  axis->taps = get_most_taps(input_count, output_count);
  axis->weights = memory;
  axis->weight_sums = axis->weights + (size_t)output_count * axis->taps;
  axis->firsts = (int64_t*)(axis->weight_sums + output_count);
  axis->counts = (uint32_t*)(axis->firsts + output_count);
  for(uint32_t index = 0; index < output_count; index++) {
    /* the centre in input pixels */
    double centre = (index + 0.5) / scale - 0.5;
    int64_t first = (int64_t)ceil(centre - radius);
    int64_t last = (int64_t)floor(centre + radius);
    if(first < 0) first = 0;
    if(last > (int64_t)input_count - 1) last = input_count - 1;
    double* weights = axis->weights + (size_t)index * axis->taps;
    double weight_sum = 0;
    uint32_t count = 0;
    for(int64_t input = first; input <= last; input++) {
      weights[count] = get_lanczos((input - centre) * scale);
      weight_sum += weights[count];
      count++;
    }
    if(weight_sum == 0) weight_sum = 1;
    axis->weight_sums[index] = weight_sum;
    axis->firsts[index] = first;
    axis->counts[index] = count;
  }
  return (char*)memory + get_filter_bytes(input_count, output_count);
}

/* One output sample along a run of inputs (stride floats apart): output
 * pixel index of the axis's filter; RGB at once. */
static void sample(const float* source, size_t stride, const filter* axis,
                   uint32_t index, float out[3]) {
  const double* weights = axis->weights + (size_t)index * axis->taps;
  const float* pixel = source + (size_t)axis->firsts[index] * stride;
  double sums[3] = {0, 0, 0};
  for(uint32_t tap = 0; tap < axis->counts[index]; tap++) {
    sums[0] += weights[tap] * pixel[0];
    sums[1] += weights[tap] * pixel[1];
    sums[2] += weights[tap] * pixel[2];
    pixel += stride;
  }
  double weight_sum = axis->weight_sums[index];
  out[0] = (float)(sums[0] / weight_sum);
  out[1] = (float)(sums[1] / weight_sum);
  out[2] = (float)(sums[2] / weight_sum);
}

int32_t ft_resize(const float* input, uint32_t width, uint32_t height,
                  float* output, uint32_t output_width, uint32_t output_height,
                  void* scratch, ft_err* error) {
  if(width < 1 || height < 1 || output_width < 1 || output_height < 1) {
    return ft_fail(error, "resize: empty image");
  }
  if(output_width > width || output_height > height) {
    return ft_fail(error, "resize: %ux%u -> %ux%u would upscale",
                   (unsigned)width, (unsigned)height, (unsigned)output_width,
                   (unsigned)output_height);
  }
  if(output_width == width && output_height == height) {
    memmove(output, input, (size_t)width * height * 3 * sizeof *output);
    return 0;
  }
  float* rows = scratch;
  /* the filters after the rows (ft_get_resize_scratch_bytes' layout) */
  void* filters =
    (char*)scratch +
    round_to_doubles((size_t)height * output_width * 3 * sizeof(float));
  filter across;
  filter down;
  filters = make_filter(width, output_width, filters, &across);
  make_filter(height, output_height, filters, &down);
  /* rows: width -> output_width */
  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t x = 0; x < output_width; x++) {
      sample(input + (size_t)y * width * 3, 3, &across, x,
             rows + ((size_t)y * output_width + x) * 3);
    }
  }
  /* columns: height -> output_height */
  for(uint32_t x = 0; x < output_width; x++) {
    for(uint32_t y = 0; y < output_height; y++) {
      sample(rows + (size_t)x * 3, (size_t)output_width * 3, &down, y,
             output + ((size_t)y * output_width + x) * 3);
    }
  }
  return 0;
}
