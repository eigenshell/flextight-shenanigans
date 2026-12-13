/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_ORIENT_H
#define QX_ORIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_orient_model.h"

typedef enum qx_orient_buffer {
  QX_ORIENT_BUFFER_WEIGHTS,
  QX_ORIENT_BUFFER_UNIFORMS,
  QX_ORIENT_BUFFER_FIRST_ACTIVATION,
  QX_ORIENT_BUFFER_SECOND_ACTIVATION,
  QX_ORIENT_BUFFER_POOLED,
  QX_ORIENT_BUFFER_LOGITS,
  QX_ORIENT_BUFFER_PROBABILITIES,
  QX_ORIENT_BUFFER_READ,
  QX_ORIENT_BUFFER_COUNT
} qx_orient_buffer;

typedef struct qx_orient_network {
  bool is_open;
  qx_orient_model shapes_without_weights;
  uint32_t buffers[QX_ORIENT_BUFFER_COUNT];
  uint32_t bind_groups[QX_ORIENT_LAYERS_MOST + 1];
  float* malloced_input_planes;
} qx_orient_network;

int qx_orient_network_open(qx_orient_model* model_whose_weights_it_takes,
                           qx_orient_network* network, ft_err* error);

void qx_orient_network_close(qx_orient_network* network);

int qx_orient_classify(qx_orient_network* network, const uint8_t* rgba,
                       int32_t width, int32_t height,
                       float probabilities[QX_ORIENT_CLASSES], ft_err* error);

#endif
