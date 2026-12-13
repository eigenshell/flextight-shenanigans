/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "ft_atrous.h"
#include "ft_jpeg_blocks.h"
#include "ft_nr.h"
#include "ft_nr_backend.h"
#include "qx_develop.h"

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

typedef struct qx_gpu_develop_frame {
  uint32_t width, height, thumb_width;
  uint32_t is_black_and_white;
  uint32_t is_clip_only;
  float bw_luminance_weights[3];
  float scanner_to_rec2020[9];
  float linear_rec2020_to_linear_target[9];
  float target_linear_to_xyz[9];
  float xyz_to_target_linear[9];
  const float* film_to_linear;
  const float* cube_nodes_or_null_without_colour_stage;
  const float* target_max_chroma;
  const float* rec2020_max_chroma;
  const float* curve_by_sqrt_value;
  const uint32_t* thumb_column_of_each_frame_column_or_null_without_thumbnail;
  const ft_jpeg_block_tables* jpeg_tables;
} qx_gpu_develop_frame;
STATIC_ASSERT(
  offsetof(qx_gpu_develop_frame, bw_luminance_weights) == 20 &&
    offsetof(qx_gpu_develop_frame, scanner_to_rec2020) == 32 &&
    offsetof(qx_gpu_develop_frame, linear_rec2020_to_linear_target) == 68 &&
    offsetof(qx_gpu_develop_frame, target_linear_to_xyz) == 104 &&
    offsetof(qx_gpu_develop_frame, xyz_to_target_linear) == 140 &&
    offsetof(qx_gpu_develop_frame, film_to_linear) == 176 &&
    offsetof(qx_gpu_develop_frame, cube_nodes_or_null_without_colour_stage) ==
      180 &&
    offsetof(qx_gpu_develop_frame, target_max_chroma) == 184 &&
    offsetof(qx_gpu_develop_frame, rec2020_max_chroma) == 188 &&
    offsetof(qx_gpu_develop_frame, curve_by_sqrt_value) == 192 &&
    offsetof(qx_gpu_develop_frame,
             thumb_column_of_each_frame_column_or_null_without_thumbnail) ==
      196 &&
    offsetof(qx_gpu_develop_frame, jpeg_tables) == 200 &&
    sizeof(qx_gpu_develop_frame) == 204,
  qx_gpu_develop_frame_layout_is_gpu_js);

QX_GPU_IMPORT("develop_open")
int32_t qx_gpu_develop_open(const qx_gpu_develop_frame* frame);

QX_GPU_IMPORT("develop_band")
void qx_gpu_develop_band(int32_t develop, const float* rows, uint32_t row_count,
                         uint32_t first_row, int16_t* coefficients,
                         float* thumb_column_sums_by_row);

QX_GPU_IMPORT("develop_close")
void qx_gpu_develop_close_freeing_buffers_without_awaiting(int32_t develop);

struct qx_develop {
  int32_t gpu;
  uint32_t width, height, thumb_width;
  float* thumb_column_sums_by_row;
};

static void copy_matrix_as_float(const double* matrix, float* into) {
  for(uint32_t index = 0; index < 9; index++)
    into[index] = (float)matrix[index];
}

static void get_gpu_develop_frame(const qx_develop_frame* frame,
                                  qx_gpu_develop_frame* gpu) {
  ft_print_tables print;
  ft_output_tables output;
  ft_borrow_print_tables(frame->print, &print);
  ft_borrow_output_tables(frame->output, &output);
  gpu->width = frame->width;
  gpu->height = frame->height;
  gpu->thumb_width = frame->thumb_width_or_0_without_thumbnail;
  gpu->is_black_and_white = print.is_black_and_white;
  gpu->is_clip_only = output.is_clip_only;
  for(uint32_t channel = 0; channel < 3; channel++)
    gpu->bw_luminance_weights[channel] = print.bw_luminance_weights[channel];
  for(uint32_t index = 0; index < 9; index++) {
    gpu->scanner_to_rec2020[index] = print.scanner_to_rec2020[index];
    gpu->linear_rec2020_to_linear_target[index] =
      output.linear_rec2020_to_linear_target[index];
  }
  copy_matrix_as_float(output.target_linear_to_xyz, gpu->target_linear_to_xyz);
  copy_matrix_as_float(output.xyz_to_target_linear, gpu->xyz_to_target_linear);
  gpu->film_to_linear = print.film_to_linear;
  gpu->cube_nodes_or_null_without_colour_stage =
    print.has_colour_stage ? print.cube_nodes_or_null_without_colour_stage
                           : NULL;
  gpu->target_max_chroma = output.target_max_chroma;
  gpu->rec2020_max_chroma = output.rec2020_max_chroma;
  gpu->curve_by_sqrt_value = output.curve_by_sqrt_value;
  gpu->thumb_column_of_each_frame_column_or_null_without_thumbnail =
    qx_develop_frame_has_thumbnail(frame)
      ? frame->thumb_column_of_each_frame_column
      : NULL;
  gpu->jpeg_tables = frame->jpeg_tables;
}

static int32_t open_on_the_gpu_before_allocating_as_a_lost_device_throws(
  const qx_develop_frame* frame) {
  qx_gpu_develop_frame gpu;
  get_gpu_develop_frame(frame, &gpu);
  return qx_gpu_develop_open(&gpu);
}

qx_develop* qx_develop_open(const qx_develop_frame* frame, ft_err* error) {
  qx_develop* develop;
  int32_t opened;
  uint32_t thumb_width = frame->thumb_width_or_0_without_thumbnail;
  if(qx_develop_refuse_a_frame_neither_side_can_develop(frame, error))
    return NULL;
  opened = open_on_the_gpu_before_allocating_as_a_lost_device_throws(frame);
  develop = calloc(1, sizeof *develop);
  if(develop && thumb_width)
    develop->thumb_column_sums_by_row =
      malloc((size_t)QX_DEVELOP_BAND_ROWS * thumb_width * 3 * sizeof(float));
  if(!develop || (thumb_width && !develop->thumb_column_sums_by_row)) {
    qx_gpu_develop_close_freeing_buffers_without_awaiting(opened);
    free(develop);
    return ft_fail(error, "out of memory"), NULL;
  }
  develop->gpu = opened;
  develop->width = frame->width;
  develop->height = frame->height;
  develop->thumb_width = thumb_width;
  return develop;
}

int32_t qx_develop_band(qx_develop* develop, const float* rows,
                        uint32_t row_count, uint32_t first_row,
                        int16_t* coefficients, double* thumb_column_sums_by_row,
                        ft_err* error) {
  size_t sum_count = (size_t)row_count * develop->thumb_width * 3;
  if(row_count == 0 ||
     row_count > QX_DEVELOP_BAND_ROWS ||
     first_row % QX_DEVELOP_BAND_ROWS ||
     first_row >= develop->height ||
     row_count > develop->height - first_row)
    return ft_fail(error, "develop: rows %u+%u are not a band of the %u",
                   (unsigned)first_row, (unsigned)row_count,
                   (unsigned)develop->height);
  qx_gpu_develop_band(develop->gpu, rows, row_count, first_row, coefficients,
                      develop->thumb_column_sums_by_row);
  for(size_t index = 0; index < sum_count; index++)
    thumb_column_sums_by_row[index] = develop->thumb_column_sums_by_row[index];
  return 0;
}

void qx_develop_close(qx_develop* develop) {
  if(!develop) return;
  if(develop->gpu)
    qx_gpu_develop_close_freeing_buffers_without_awaiting(develop->gpu);
  free(develop->thumb_column_sums_by_row);
  free(develop);
}
