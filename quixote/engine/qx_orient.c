/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_orient.h"

#include <stdlib.h>
#include <string.h>

#include "qx_net_gpu.h"

#define FLOAT_BYTES 4
#define UNIFORM_WORDS 16
#define UNIFORM_WORD_BYTES 4
#define UNIFORM_BINDING_BYTES (UNIFORM_WORDS * UNIFORM_WORD_BYTES)
#define WEBGPU_DEFAULT_MIN_UNIFORM_BUFFER_OFFSET_ALIGNMENT 256
#define UNIFORM_SLOT_BYTES WEBGPU_DEFAULT_MIN_UNIFORM_BUFFER_OFFSET_ALIGNMENT
#define CONV_WORKGROUP_SIDE 8
#define GAP_WORKGROUP_SIZE 64
#define STORAGE_BUFFERS_MOST 3
#define CLASS_BYTES (QX_ORIENT_CLASSES * FLOAT_BYTES)

enum {
  UNIFORM_INPUT_SIDE,
  UNIFORM_OUTPUT_SIDE,
  UNIFORM_INPUT_CHANNELS,
  UNIFORM_OUTPUT_CHANNELS,
  UNIFORM_KERNEL_SIDE,
  UNIFORM_STRIDE,
  UNIFORM_RELU,
  UNIFORM_WEIGHTS_AT,
  UNIFORM_BIASES_AT
};

static const char* const PIPELINE_CONV = "orient/conv";
static const char* const PIPELINE_GAP = "orient/gap";
static const char* const PIPELINE_LINEAR = "orient/linear";
static const char* const PIPELINE_SOFTMAX = "orient/softmax";

static uint32_t whole_groups(uint32_t count, uint32_t group_size) {
  return (count + group_size - 1) / group_size;
}

static size_t input_bytes(void) {
  return (size_t)QX_ORIENT_INPUT_PLANES *
         QX_ORIENT_INPUT_SIDE_PIXELS *
         QX_ORIENT_INPUT_SIDE_PIXELS *
         FLOAT_BYTES;
}

static uint32_t gap_channels(const qx_orient_model* model) {
  return model->layers[model->layer_count - 2].input_channels;
}

static uint32_t activation_after(uint32_t layer_index) {
  return layer_index % 2 == 0 ? QX_ORIENT_BUFFER_SECOND_ACTIVATION
                              : QX_ORIENT_BUFFER_FIRST_ACTIVATION;
}

static uint32_t activation_before(uint32_t layer_index) {
  return layer_index % 2 == 0 ? QX_ORIENT_BUFFER_FIRST_ACTIVATION
                              : QX_ORIENT_BUFFER_SECOND_ACTIVATION;
}

static int make_buffers(qx_orient_network* network, ft_err* error) {
  const qx_orient_model* model = &network->shapes_without_weights;
  size_t sizes[QX_ORIENT_BUFFER_COUNT] = {
    [QX_ORIENT_BUFFER_WEIGHTS] = model->float_count * FLOAT_BYTES,
    [QX_ORIENT_BUFFER_UNIFORMS] =
      ((size_t)model->layer_count + 1) * UNIFORM_SLOT_BYTES,
    [QX_ORIENT_BUFFER_FIRST_ACTIVATION] =
      (size_t)model->most_activation_floats * FLOAT_BYTES,
    [QX_ORIENT_BUFFER_SECOND_ACTIVATION] =
      (size_t)model->most_activation_floats * FLOAT_BYTES,
    [QX_ORIENT_BUFFER_POOLED] = (size_t)gap_channels(model) * FLOAT_BYTES,
    [QX_ORIENT_BUFFER_LOGITS] = CLASS_BYTES,
    [QX_ORIENT_BUFFER_PROBABILITIES] = CLASS_BYTES,
    [QX_ORIENT_BUFFER_READ] = CLASS_BYTES,
  };
  const uint32_t usages[QX_ORIENT_BUFFER_COUNT] = {
    [QX_ORIENT_BUFFER_WEIGHTS] = QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_DST,
    [QX_ORIENT_BUFFER_UNIFORMS] = QX_NET_GPU_UNIFORM | QX_NET_GPU_COPY_DST,
    [QX_ORIENT_BUFFER_FIRST_ACTIVATION] =
      QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_DST,
    [QX_ORIENT_BUFFER_SECOND_ACTIVATION] =
      QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_DST,
    [QX_ORIENT_BUFFER_POOLED] = QX_NET_GPU_STORAGE,
    [QX_ORIENT_BUFFER_LOGITS] = QX_NET_GPU_STORAGE,
    [QX_ORIENT_BUFFER_PROBABILITIES] = QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_SRC,
    [QX_ORIENT_BUFFER_READ] = QX_NET_GPU_MAP_READ | QX_NET_GPU_COPY_DST,
  };
  if(sizes[QX_ORIENT_BUFFER_FIRST_ACTIVATION] < input_bytes()) {
    sizes[QX_ORIENT_BUFFER_FIRST_ACTIVATION] = input_bytes();
  }
  for(uint32_t which = 0; which < QX_ORIENT_BUFFER_COUNT; which++) {
    network->buffers[which] = qx_net_gpu_buffer(sizes[which], usages[which]);
    if(network->buffers[which] == 0) {
      return ft_fail(error, "orientation: the GPU gave no buffer of %lu bytes",
                     (unsigned long)sizes[which]);
    }
  }
  return 0;
}

static void write_uniforms(qx_orient_network* network, uint32_t slot,
                           const qx_orient_layer* layer) {
  uint32_t words[UNIFORM_WORDS];
  memset(words, 0, sizeof words);
  words[UNIFORM_INPUT_SIDE] = layer->input_side_pixels;
  words[UNIFORM_OUTPUT_SIDE] = layer->output_side_pixels;
  words[UNIFORM_INPUT_CHANNELS] = layer->input_channels;
  words[UNIFORM_OUTPUT_CHANNELS] = layer->output_channels;
  words[UNIFORM_KERNEL_SIDE] = layer->kernel_side;
  words[UNIFORM_STRIDE] = layer->stride;
  words[UNIFORM_RELU] = layer->is_relu ? 1 : 0;
  words[UNIFORM_WEIGHTS_AT] = layer->weights_offset_floats;
  words[UNIFORM_BIASES_AT] = layer->biases_offset_floats;
  qx_net_gpu_write(network->buffers[QX_ORIENT_BUFFER_UNIFORMS],
                   (size_t)slot * UNIFORM_SLOT_BYTES, words, sizeof words);
}

static uint32_t bind(qx_orient_network* network, const char* pipeline,
                     uint32_t slot, const qx_orient_buffer* storage,
                     uint32_t storage_count) {
  uint32_t ids[STORAGE_BUFFERS_MOST];
  for(uint32_t n = 0; n < storage_count; n++) {
    ids[n] = network->buffers[storage[n]];
  }
  return qx_net_gpu_bind(pipeline, network->buffers[QX_ORIENT_BUFFER_UNIFORMS],
                         (size_t)slot * UNIFORM_SLOT_BYTES,
                         UNIFORM_BINDING_BYTES, ids, storage_count);
}

static uint32_t bind_layer(qx_orient_network* network, uint32_t index) {
  const qx_orient_layer* layer = &network->shapes_without_weights.layers[index];
  switch(layer->kind) {
    case QX_ORIENT_LAYER_CONV: {
      qx_orient_buffer storage[] = {QX_ORIENT_BUFFER_WEIGHTS,
                                    activation_before(index),
                                    activation_after(index)};
      return bind(network, PIPELINE_CONV, index, storage, 3);
    }
    case QX_ORIENT_LAYER_GAP: {
      qx_orient_buffer storage[] = {activation_before(index),
                                    QX_ORIENT_BUFFER_POOLED};
      return bind(network, PIPELINE_GAP, index, storage, 2);
    }
    case QX_ORIENT_LAYER_LINEAR: {
      qx_orient_buffer storage[] = {QX_ORIENT_BUFFER_WEIGHTS,
                                    QX_ORIENT_BUFFER_POOLED,
                                    QX_ORIENT_BUFFER_LOGITS};
      return bind(network, PIPELINE_LINEAR, index, storage, 3);
    }
  }
  return 0;
}

static int bind_every_step(qx_orient_network* network, ft_err* error) {
  const qx_orient_model* model = &network->shapes_without_weights;
  for(uint32_t index = 0; index < model->layer_count; index++) {
    write_uniforms(network, index, &model->layers[index]);
    network->bind_groups[index] = bind_layer(network, index);
    if(network->bind_groups[index] == 0) {
      return ft_fail(error, "orientation: the GPU bound no layer %u",
                     (unsigned)index);
    }
  }
  qx_orient_layer softmax;
  memset(&softmax, 0, sizeof softmax);
  softmax.input_channels = QX_ORIENT_CLASSES;
  softmax.output_channels = QX_ORIENT_CLASSES;
  write_uniforms(network, model->layer_count, &softmax);
  qx_orient_buffer storage[] = {QX_ORIENT_BUFFER_LOGITS,
                                QX_ORIENT_BUFFER_PROBABILITIES};
  network->bind_groups[model->layer_count] =
    bind(network, PIPELINE_SOFTMAX, model->layer_count, storage, 2);
  if(network->bind_groups[model->layer_count] == 0) {
    return ft_fail(error, "orientation: the GPU bound no softmax");
  }
  return 0;
}

int qx_orient_network_open(qx_orient_model* model_whose_weights_it_takes,
                           qx_orient_network* network, ft_err* error) {
  memset(network, 0, sizeof *network);
  network->shapes_without_weights = *model_whose_weights_it_takes;
  float* weights = model_whose_weights_it_takes->malloced_weights_and_biases;
  model_whose_weights_it_takes->malloced_weights_and_biases = NULL;
  network->shapes_without_weights.malloced_weights_and_biases = NULL;
  network->malloced_input_planes = malloc(input_bytes());
  int rc = network->malloced_input_planes == NULL
             ? ft_fail(error, "out of memory")
             : make_buffers(network, error);
  if(rc == 0) {
    qx_net_gpu_write(network->buffers[QX_ORIENT_BUFFER_WEIGHTS], 0, weights,
                     network->shapes_without_weights.float_count * FLOAT_BYTES);
    rc = bind_every_step(network, error);
  }
  free(weights);
  if(rc != 0) {
    qx_orient_network_close(network);
    return -1;
  }
  network->is_open = true;
  return 0;
}

void qx_orient_network_close(qx_orient_network* network) {
  for(uint32_t n = 0; n < QX_ORIENT_LAYERS_MOST + 1; n++) {
    if(network->bind_groups[n] != 0)
      qx_net_gpu_release(network->bind_groups[n]);
    network->bind_groups[n] = 0;
  }
  for(uint32_t which = 0; which < QX_ORIENT_BUFFER_COUNT; which++) {
    if(network->buffers[which] != 0)
      qx_net_gpu_release(network->buffers[which]);
    network->buffers[which] = 0;
  }
  free(network->malloced_input_planes);
  network->malloced_input_planes = NULL;
  network->is_open = false;
}

static void dispatch_layer(const qx_orient_network* network, uint32_t index) {
  const qx_orient_layer* layer = &network->shapes_without_weights.layers[index];
  uint32_t group = network->bind_groups[index];
  switch(layer->kind) {
    case QX_ORIENT_LAYER_CONV: {
      uint32_t across =
        whole_groups(layer->output_side_pixels, CONV_WORKGROUP_SIDE);
      qx_net_gpu_dispatch(group, across, across, layer->output_channels);
      return;
    }
    case QX_ORIENT_LAYER_GAP:
      qx_net_gpu_dispatch(
        group, whole_groups(layer->input_channels, GAP_WORKGROUP_SIZE), 1, 1);
      return;
    case QX_ORIENT_LAYER_LINEAR:
      qx_net_gpu_dispatch(group, 1, 1, 1);
      return;
  }
}

int qx_orient_classify(qx_orient_network* network, const uint8_t* rgba,
                       int32_t width, int32_t height,
                       float probabilities[QX_ORIENT_CLASSES], ft_err* error) {
  if(network->is_open == false) {
    return ft_fail(error, "orientation: the network is not on the GPU");
  }
  const qx_orient_model* model = &network->shapes_without_weights;
  qx_orient_letterbox(rgba, width, height, network->malloced_input_planes);
  qx_net_gpu_write(network->buffers[QX_ORIENT_BUFFER_FIRST_ACTIVATION], 0,
                   network->malloced_input_planes, input_bytes());
  for(uint32_t index = 0; index < model->layer_count; index++) {
    dispatch_layer(network, index);
  }
  qx_net_gpu_dispatch(network->bind_groups[model->layer_count], 1, 1, 1);
  qx_net_gpu_copy(network->buffers[QX_ORIENT_BUFFER_PROBABILITIES], 0,
                  network->buffers[QX_ORIENT_BUFFER_READ], 0, CLASS_BYTES);
  qx_net_gpu_submit();
  if(qx_net_gpu_read(network->buffers[QX_ORIENT_BUFFER_READ], CLASS_BYTES,
                     probabilities) != 0) {
    return ft_fail(error, "orientation: the GPU gave no probabilities");
  }
  return 0;
}
