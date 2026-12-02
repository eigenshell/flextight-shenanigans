/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>

#include "ft_atrous.h"
#include "ft_jpeg_blocks.h"
#include "ft_nr.h"
#include "ft_nr_backend.h"

#define QX_GPU_IMPORT(name) \
  __attribute__((import_module("qx_gpu"), import_name(name)))

#define UNIT_NOISE_SIGMA_AFTER_TRANSFORM 1

enum { PLANE_Y, PLANE_C1, PLANE_C2, PLANE_COUNT };

typedef struct qx_gpu_noise {
  float slope_per_channel[3];
  float floored_offset_per_channel[3];
  float shrink_thresholds[PLANE_COUNT][FT_ATROUS_SCALES];
} qx_gpu_noise;
#define STATIC_ASSERT(condition, name) typedef char name[(condition) ? 1 : -1]
STATIC_ASSERT(offsetof(qx_gpu_noise, floored_offset_per_channel) == 12 &&
                offsetof(qx_gpu_noise, shrink_thresholds) == 24,
              qx_gpu_noise_layout_is_gpu_js);

STATIC_ASSERT(offsetof(ft_jpeg_block_tables, ac_code_bits_by_symbol) == 512 &&
                sizeof(ft_jpeg_block_tables) == 2560,
              ft_jpeg_block_tables_layout_is_gpu_js);

QX_GPU_IMPORT("quantise_jpeg_blocks")
void qx_gpu_quantise_jpeg_blocks(const uint8_t* rgb_rows, uint32_t width,
                                 uint32_t block_rows,
                                 const ft_jpeg_block_tables* tables,
                                 int16_t* coefficients);

void ft_quantise_jpeg_blocks(const uint8_t* rgb_rows_bottom_row_repeated,
                             uint32_t width, uint32_t block_rows,
                             const ft_jpeg_block_tables* tables,
                             int16_t* coefficients_by_block_then_component) {
  qx_gpu_quantise_jpeg_blocks(rgb_rows_bottom_row_repeated, width, block_rows,
                              tables, coefficients_by_block_then_component);
}

QX_GPU_IMPORT("reduce_noise")
void qx_gpu_reduce_noise(float* rgb_pixels_in_place, uint32_t width,
                         uint32_t height, const qx_gpu_noise* noise);

static void set_plane_thresholds(float thresholds[FT_ATROUS_SCALES], double k,
                                 double sigma) {
  for(uint32_t scale = 0; scale < FT_ATROUS_SCALES; scale++) {
    thresholds[scale] = (float)(k *
                                sigma *
                                FT_ATROUS_NOISE_STD[scale] *
                                FT_ATROUS_DEFAULT_WEIGHTS[scale]);
  }
}

size_t ft_get_noise_reduction_scratch_bytes(uint32_t width, uint32_t height) {
  (void)width;
  (void)height;
  return 0;
}

void ft_reduce_sensor_noise(float* pixels, uint32_t width, uint32_t height,
                            const double profile[6], double k, double k_chroma,
                            void* scratch) {
  (void)scratch;
  if(!(k > 0) && !(k_chroma > 0)) return;
  if(width < FT_ATROUS_MIN_SIDE || height < FT_ATROUS_MIN_SIDE) return;
  qx_gpu_noise noise;
  for(uint32_t channel = 0; channel < 3; channel++) {
    double offset = profile[2 * channel + 1];
    noise.slope_per_channel[channel] = (float)profile[2 * channel];
    noise.floored_offset_per_channel[channel] =
      (float)(offset < FT_NR_MIN_OFFSET ? FT_NR_MIN_OFFSET : offset);
  }
  set_plane_thresholds(noise.shrink_thresholds[PLANE_Y], k,
                       UNIT_NOISE_SIGMA_AFTER_TRANSFORM);
  set_plane_thresholds(noise.shrink_thresholds[PLANE_C1], k_chroma,
                       UNIT_NOISE_SIGMA_AFTER_TRANSFORM);
  set_plane_thresholds(noise.shrink_thresholds[PLANE_C2], k_chroma,
                       UNIT_NOISE_SIGMA_AFTER_TRANSFORM);
  qx_gpu_reduce_noise(pixels, width, height, &noise);
}
