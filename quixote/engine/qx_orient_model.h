/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_ORIENT_MODEL_H
#define QX_ORIENT_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define QX_ORIENT_TRAINED_NETWORK_SHA256 \
  "57e01a9eff2840708ebd38192c8c2d1d0b5340e99f3a99d928443e9f951057ac"
#define QX_ORIENT_INPUT_SIDE_PIXELS 256
#define QX_ORIENT_INPUT_PLANES 3
#define QX_ORIENT_CLASSES 4
#define QX_ORIENT_DEGREES_PER_CLASS 90
#define QX_ORIENT_LAYERS_MOST 64
#define QX_ORIENT_PAD_VALUE 0.5f

typedef enum qx_orient_layer_kind {
  QX_ORIENT_LAYER_CONV = 1,
  QX_ORIENT_LAYER_GAP = 2,
  QX_ORIENT_LAYER_LINEAR = 3
} qx_orient_layer_kind;

typedef struct qx_orient_layer {
  qx_orient_layer_kind kind;
  uint32_t input_channels;
  uint32_t output_channels;
  uint32_t kernel_side;
  uint32_t stride;
  bool is_relu;
  uint32_t input_side_pixels;
  uint32_t output_side_pixels;
  uint32_t weights_offset_floats;
  uint32_t biases_offset_floats;
} qx_orient_layer;

typedef struct qx_orient_model {
  float cutoff;
  uint32_t layer_count;
  qx_orient_layer layers[QX_ORIENT_LAYERS_MOST];
  uint32_t most_activation_floats;
  float* malloced_weights_and_biases;
  size_t float_count;
} qx_orient_model;

int qx_orient_model_read(const uint8_t* file_bytes, size_t file_length_bytes,
                         qx_orient_model* model, ft_err* error);

int qx_orient_model_read_without_digest_check(const uint8_t* file_bytes,
                                              size_t file_length_bytes,
                                              qx_orient_model* model,
                                              ft_err* error);

void qx_orient_model_free(qx_orient_model* model);

int32_t qx_orient_rotation_to_turn(const float probabilities[QX_ORIENT_CLASSES],
                                   float cutoff);

void qx_orient_turn_planes(const float* planes,
                           uint32_t clockwise_quarter_turns, float* turned);

void qx_orient_vote(
  const float logits_by_turn_then_class[QX_ORIENT_CLASSES * QX_ORIENT_CLASSES],
  float probabilities[QX_ORIENT_CLASSES]);

void qx_orient_letterbox(const uint8_t* rgba, int32_t width, int32_t height,
                         float* planes);

#endif
