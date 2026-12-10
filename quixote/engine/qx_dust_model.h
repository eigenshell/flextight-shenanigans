/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_DUST_MODEL_H
#define QX_DUST_MODEL_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define QX_DUST_MEASURED_NETWORK_SHA256 \
  "da6f2597ce037fc298a0faf2876ff5664321f0ae20d001c6294c30bb57e2b7df"
#define QX_DUST_LEVELS 5
#define QX_DUST_DENSITY_PLANES 3
#define QX_DUST_BLURRED_DENSITY_PLANES 3
#define QX_DUST_SCALE_PLANES 1
#define QX_DUST_INPUT_PLANES        \
  (QX_DUST_DENSITY_PLANES +         \
   QX_DUST_BLURRED_DENSITY_PLANES + \
   QX_DUST_SCALE_PLANES)
#define QX_DUST_CONVS_PER_BLOCK 2
#define QX_DUST_DOWN_CONVS (QX_DUST_CONVS_PER_BLOCK * QX_DUST_LEVELS)
#define QX_DUST_UP_CONVS (QX_DUST_CONVS_PER_BLOCK * (QX_DUST_LEVELS - 1))
#define QX_DUST_HEAD_CONVS 1
#define QX_DUST_CONVS \
  (QX_DUST_DOWN_CONVS + QX_DUST_UP_CONVS + QX_DUST_HEAD_CONVS)

typedef struct qx_dust_conv_shape {
  uint32_t output_channels;
  uint32_t input_channels;
  uint32_t kernel_side;
} qx_dust_conv_shape;

typedef struct qx_dust_model {
  uint32_t channels_per_level[QX_DUST_LEVELS];
  qx_dust_conv_shape conv_shapes[QX_DUST_CONVS];
  uint32_t weights_offset_floats[QX_DUST_CONVS];
  uint32_t biases_offset_floats[QX_DUST_CONVS];
  float* malloced_shader_weights_and_biases;
  size_t shader_float_count;
} qx_dust_model;

int qx_dust_model_read(const uint8_t* file_bytes, size_t file_length_bytes,
                       qx_dust_model* model, ft_err* error);

int qx_dust_model_read_without_digest_check(const uint8_t* file_bytes,
                                            size_t file_length_bytes,
                                            qx_dust_model* model,
                                            ft_err* error);

void qx_dust_model_place_convs(
  const uint32_t channels_per_level[QX_DUST_LEVELS], qx_dust_model* model);

typedef enum qx_dust_blur {
  QX_DUST_BLUR_NETWORK_INPUT,
  QX_DUST_BLUR_GATE_EDGE,
  QX_DUST_BLUR_COLOUR_WEIGHT_EDGE,
  QX_DUST_BLUR_COLOUR_SMOOTHING,
  QX_DUST_BLUR_COUNT
} qx_dust_blur;

typedef struct qx_dust_kernel_span {
  uint32_t first_tap_index;
  uint32_t radius_taps;
} qx_dust_kernel_span;

void qx_dust_model_free(qx_dust_model* model);

#define QX_DUST_BLUR_TAPS_MOST 256

size_t qx_dust_blur_kernels(qx_dust_kernel_span spans[QX_DUST_BLUR_COUNT],
                            float* taps_in_blur_order, size_t capacity);

size_t qx_dust_make_gaussian_kernel(double sigma_pixels, double* taps,
                                    size_t tap_capacity);

uint32_t qx_dust_ellipse_bits_row_major(int32_t radius_0_to_2);

#endif
