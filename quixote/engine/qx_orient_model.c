/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_orient_model.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_sha256.h"

#define MAGIC "FTOR"
#define MAGIC_BYTES 4
#define VERSION_OFFSET 4
#define INPUT_SIDE_OFFSET 8
#define CUTOFF_OFFSET 12
#define LAYER_COUNT_OFFSET 16
#define HEADER_BYTES 20
#define LAYER_WORDS 6
#define WORD_BYTES 4
#define FLOAT_BYTES 4
#define FLOAT_WEIGHTS_VERSION 1
#define EIGHT_BIT_WEIGHTS_VERSION 2
#define EIGHT_BIT_MOST 127
#define REFUSAL_DIGEST_HEX_DIGITS 12
#define CHANNELS_MOST 4096
#define ACTIVATION_FLOATS_MOST (32u << 20)
#define FLOATS_MOST (64u << 20)
#define BYTE_FULL_SCALE 255.0f

enum {
  LAYER_KIND,
  LAYER_INPUTS,
  LAYER_OUTPUTS,
  LAYER_KERNEL_SIDE,
  LAYER_STRIDE,
  LAYER_RELU
};

static int check_digest_is_the_trained_network(const uint8_t* bytes,
                                               size_t length, ft_err* error) {
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  ft_sha256(bytes, length, digest);
  ft_sha256_hex(digest, hex);
  if(strcmp(hex, QX_ORIENT_TRAINED_NETWORK_SHA256) == 0) return 0;
  return ft_fail(error,
                 "orient.bin is not the orientation network this page was "
                 "built with (SHA-256 %.*s..., wants %.*s...)",
                 REFUSAL_DIGEST_HEX_DIGITS, hex, REFUSAL_DIGEST_HEX_DIGITS,
                 QX_ORIENT_TRAINED_NETWORK_SHA256);
}

static float float32_with_bits(uint32_t bits) {
  float value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

static uint32_t side_after(uint32_t side, uint32_t stride) {
  return (side + stride - 1) / stride;
}

static int read_conv(qx_orient_layer* layer, uint32_t channels, uint32_t side,
                     uint32_t layer_index, ft_err* error) {
  if(layer->input_channels != channels ||
     layer->output_channels == 0 ||
     layer->output_channels > CHANNELS_MOST ||
     (layer->kernel_side != 1 && layer->kernel_side != 3) ||
     (layer->stride != 1 && layer->stride != 2)) {
    return ft_fail(error,
                   "orient.bin: conv %u is %u -> %u, kernel %u, stride %u "
                   "after %u channels",
                   (unsigned)layer_index, (unsigned)layer->input_channels,
                   (unsigned)layer->output_channels,
                   (unsigned)layer->kernel_side, (unsigned)layer->stride,
                   (unsigned)channels);
  }
  layer->input_side_pixels = side;
  layer->output_side_pixels = side_after(side, layer->stride);
  return 0;
}

static int read_layers(const uint8_t* bytes, qx_orient_model* model,
                       ft_err* error) {
  uint32_t channels = QX_ORIENT_INPUT_PLANES;
  uint32_t side = QX_ORIENT_INPUT_SIDE_PIXELS;
  uint64_t floats = 0;
  uint64_t most_activation = (uint64_t)QX_ORIENT_INPUT_PLANES * side * side;
  for(uint32_t n = 0; n < model->layer_count; n++) {
    const uint8_t* at =
      bytes + HEADER_BYTES + (size_t)n * LAYER_WORDS * WORD_BYTES;
    qx_orient_layer* layer = &model->layers[n];
    uint32_t kind = ft_read_little_endian32(at + LAYER_KIND * WORD_BYTES);
    layer->kind = (qx_orient_layer_kind)kind;
    layer->input_channels =
      ft_read_little_endian32(at + LAYER_INPUTS * WORD_BYTES);
    layer->output_channels =
      ft_read_little_endian32(at + LAYER_OUTPUTS * WORD_BYTES);
    layer->kernel_side =
      ft_read_little_endian32(at + LAYER_KERNEL_SIDE * WORD_BYTES);
    layer->stride = ft_read_little_endian32(at + LAYER_STRIDE * WORD_BYTES);
    uint32_t relu = ft_read_little_endian32(at + LAYER_RELU * WORD_BYTES);
    if(relu > 1) {
      return ft_fail(error, "orient.bin: layer %u relu %u", (unsigned)n,
                     (unsigned)relu);
    }
    layer->is_relu = relu == 1;
    bool is_last = n + 1 == model->layer_count;
    bool is_gap_place = n + 2 == model->layer_count;
    if(kind == QX_ORIENT_LAYER_CONV &&
       is_last == false &&
       is_gap_place == false) {
      if(read_conv(layer, channels, side, n, error) != 0) return -1;
      channels = layer->output_channels;
      side = layer->output_side_pixels;
      uint64_t outputs = (uint64_t)channels * side * side;
      if(outputs > most_activation) most_activation = outputs;
    } else if(kind == QX_ORIENT_LAYER_GAP && is_gap_place) {
      if(layer->input_channels != channels) {
        return ft_fail(error, "orient.bin: gap of %u channels after %u",
                       (unsigned)layer->input_channels, (unsigned)channels);
      }
      layer->output_channels = channels;
      layer->input_side_pixels = side;
      layer->output_side_pixels = 1;
      side = 1;
      continue;
    } else if(kind == QX_ORIENT_LAYER_LINEAR && is_last) {
      if(layer->input_channels != channels ||
         layer->output_channels != QX_ORIENT_CLASSES) {
        return ft_fail(error, "orient.bin: linear %u -> %u after %u channels",
                       (unsigned)layer->input_channels,
                       (unsigned)layer->output_channels, (unsigned)channels);
      }
      layer->input_side_pixels = 1;
      layer->output_side_pixels = 1;
    } else {
      return ft_fail(error,
                     "orient.bin: layer %u is kind %u: convs, then one gap, "
                     "then one linear",
                     (unsigned)n, (unsigned)kind);
    }
    uint64_t taps = layer->kind == QX_ORIENT_LAYER_CONV
                      ? (uint64_t)layer->kernel_side * layer->kernel_side
                      : 1;
    uint64_t weights =
      (uint64_t)layer->output_channels * layer->input_channels * taps;
    layer->weights_offset_floats = (uint32_t)floats;
    floats += weights;
    layer->biases_offset_floats = (uint32_t)floats;
    floats += layer->output_channels;
    if(floats > FLOATS_MOST) return ft_fail(error, "orient.bin: too large");
  }
  if(most_activation > ACTIVATION_FLOATS_MOST) {
    return ft_fail(error, "orient.bin: a layer of %lu floats is too large",
                   (unsigned long)most_activation);
  }
  model->float_count = (size_t)floats;
  model->most_activation_floats = (uint32_t)most_activation;
  return 0;
}

static int read_float_weights(const uint8_t* data, size_t length_bytes,
                              qx_orient_model* model, ft_err* error) {
  if(length_bytes / FLOAT_BYTES != model->float_count ||
     length_bytes % FLOAT_BYTES != 0) {
    return ft_fail(error, "orient.bin: %lu bytes of weights, wants %lu",
                   (unsigned long)length_bytes,
                   (unsigned long)(model->float_count * FLOAT_BYTES));
  }
  for(size_t n = 0; n < model->float_count; n++) {
    model->malloced_weights_and_biases[n] =
      float32_with_bits(ft_read_little_endian32(data + n * FLOAT_BYTES));
  }
  return 0;
}

static size_t padded_to_whole_words(size_t bytes) {
  return (bytes + WORD_BYTES - 1) / WORD_BYTES * WORD_BYTES;
}

static size_t eight_bit_bytes(const qx_orient_model* model) {
  size_t bytes = 0;
  for(uint32_t n = 0; n < model->layer_count; n++) {
    const qx_orient_layer* layer = &model->layers[n];
    if(layer->kind == QX_ORIENT_LAYER_GAP) continue;
    size_t outputs = layer->output_channels;
    size_t weights = layer->biases_offset_floats - layer->weights_offset_floats;
    bytes += 2 * FLOAT_BYTES * outputs + padded_to_whole_words(weights);
  }
  return bytes;
}

static int read_eight_bit_layer(const uint8_t* at, const qx_orient_layer* layer,
                                float* floats, ft_err* error) {
  uint32_t outputs = layer->output_channels;
  size_t weights = layer->biases_offset_floats - layer->weights_offset_floats;
  size_t per_output = weights / outputs;
  const uint8_t* quantised = at + (size_t)FLOAT_BYTES * outputs;
  const uint8_t* biases = quantised + padded_to_whole_words(weights);
  for(size_t pad = weights; pad < padded_to_whole_words(weights); pad++) {
    if(quantised[pad] != 0) {
      return ft_fail(error, "orient.bin: padding after 8-bit weights");
    }
  }
  for(uint32_t o = 0; o < outputs; o++) {
    float scale =
      float32_with_bits(ft_read_little_endian32(at + (size_t)FLOAT_BYTES * o));
    if(!(scale >= 0 && scale < 1e30f)) {
      return ft_fail(error, "orient.bin: a weight scale that is no number");
    }
    for(size_t k = 0; k < per_output; k++) {
      int8_t q = (int8_t)quantised[o * per_output + k];
      if(q < -EIGHT_BIT_MOST) {
        return ft_fail(error, "orient.bin: an 8-bit weight of -128");
      }
      floats[layer->weights_offset_floats + o * per_output + k] =
        (float)q * scale;
    }
    floats[layer->biases_offset_floats + o] = float32_with_bits(
      ft_read_little_endian32(biases + (size_t)FLOAT_BYTES * o));
  }
  return 0;
}

static int read_eight_bit_weights(const uint8_t* data, size_t length_bytes,
                                  qx_orient_model* model, ft_err* error) {
  size_t wanted = eight_bit_bytes(model);
  if(length_bytes != wanted) {
    return ft_fail(error, "orient.bin: %lu bytes of 8-bit weights, wants %lu",
                   (unsigned long)length_bytes, (unsigned long)wanted);
  }
  size_t at = 0;
  for(uint32_t n = 0; n < model->layer_count; n++) {
    const qx_orient_layer* layer = &model->layers[n];
    if(layer->kind == QX_ORIENT_LAYER_GAP) continue;
    if(read_eight_bit_layer(data + at, layer,
                            model->malloced_weights_and_biases, error) != 0) {
      return -1;
    }
    size_t weights = layer->biases_offset_floats - layer->weights_offset_floats;
    at += 2 * FLOAT_BYTES * (size_t)layer->output_channels +
          padded_to_whole_words(weights);
  }
  return 0;
}

int qx_orient_model_read(const uint8_t* file_bytes, size_t file_length_bytes,
                         qx_orient_model* model, ft_err* error) {
  memset(model, 0, sizeof *model);
  if(check_digest_is_the_trained_network(file_bytes, file_length_bytes,
                                         error) != 0) {
    return -1;
  }
  return qx_orient_model_read_without_digest_check(
    file_bytes, file_length_bytes, model, error);
}

int qx_orient_model_read_without_digest_check(const uint8_t* file_bytes,
                                              size_t file_length_bytes,
                                              qx_orient_model* model,
                                              ft_err* error) {
  memset(model, 0, sizeof *model);
  if(file_length_bytes < HEADER_BYTES ||
     memcmp(file_bytes, MAGIC, MAGIC_BYTES) != 0) {
    return ft_fail(error, "orient.bin: not an orientation network");
  }
  uint32_t version = ft_read_little_endian32(file_bytes + VERSION_OFFSET);
  if(version != FLOAT_WEIGHTS_VERSION && version != EIGHT_BIT_WEIGHTS_VERSION) {
    return ft_fail(error, "orient.bin: version %u, this page reads 1 and 2",
                   (unsigned)version);
  }
  uint32_t side = ft_read_little_endian32(file_bytes + INPUT_SIDE_OFFSET);
  if(side != QX_ORIENT_INPUT_SIDE_PIXELS) {
    return ft_fail(error, "orient.bin: input side %u, not %d", (unsigned)side,
                   QX_ORIENT_INPUT_SIDE_PIXELS);
  }
  model->cutoff =
    float32_with_bits(ft_read_little_endian32(file_bytes + CUTOFF_OFFSET));
  if(!(model->cutoff >= 0 && model->cutoff <= 1)) {
    return ft_fail(error, "orient.bin: a cutoff outside 0 to 1");
  }
  model->layer_count = ft_read_little_endian32(file_bytes + LAYER_COUNT_OFFSET);
  if(model->layer_count < 2 || model->layer_count > QX_ORIENT_LAYERS_MOST) {
    return ft_fail(error, "orient.bin: %u layers, 2 to %d",
                   (unsigned)model->layer_count, QX_ORIENT_LAYERS_MOST);
  }
  size_t layers_end =
    HEADER_BYTES + (size_t)model->layer_count * LAYER_WORDS * WORD_BYTES;
  if(file_length_bytes < layers_end) {
    return ft_fail(error, "orient.bin: ends early");
  }
  if(read_layers(file_bytes, model, error) != 0) return -1;
  model->malloced_weights_and_biases =
    malloc(model->float_count * sizeof *model->malloced_weights_and_biases);
  if(model->malloced_weights_and_biases == NULL) {
    return ft_fail(error, "out of memory");
  }
  int rc =
    version == FLOAT_WEIGHTS_VERSION
      ? read_float_weights(file_bytes + layers_end,
                           file_length_bytes - layers_end, model, error)
      : read_eight_bit_weights(file_bytes + layers_end,
                               file_length_bytes - layers_end, model, error);
  if(rc != 0) qx_orient_model_free(model);
  return rc;
}

void qx_orient_model_free(qx_orient_model* model) {
  free(model->malloced_weights_and_biases);
  model->malloced_weights_and_biases = NULL;
}

int32_t qx_orient_rotation_to_turn(const float probabilities[QX_ORIENT_CLASSES],
                                   float cutoff) {
  int32_t top = 0;
  for(int32_t k = 1; k < QX_ORIENT_CLASSES; k++) {
    if(probabilities[k] > probabilities[top]) top = k;
  }
  if(!(probabilities[top] >= cutoff)) return 0;
  return top * QX_ORIENT_DEGREES_PER_CLASS;
}

void qx_orient_letterbox(const uint8_t* rgba, int32_t width, int32_t height,
                         float* planes) {
  const int32_t side = QX_ORIENT_INPUT_SIDE_PIXELS;
  const size_t plane_floats = (size_t)side * side;
  for(size_t n = 0; n < QX_ORIENT_INPUT_PLANES * plane_floats; n++) {
    planes[n] = QX_ORIENT_PAD_VALUE;
  }
  int32_t shown_width = width < side ? width : side;
  int32_t shown_height = height < side ? height : side;
  int32_t left = (side - shown_width) / 2;
  int32_t top = (side - shown_height) / 2;
  for(int32_t y = 0; y < shown_height; y++) {
    for(int32_t x = 0; x < shown_width; x++) {
      const uint8_t* pixel = rgba + ((size_t)y * width + x) * 4;
      size_t at = (size_t)(top + y) * side + (size_t)(left + x);
      for(int32_t plane = 0; plane < QX_ORIENT_INPUT_PLANES; plane++) {
        planes[plane * plane_floats + at] = pixel[plane] / BYTE_FULL_SCALE;
      }
    }
  }
}

void qx_orient_turn_planes(const float* planes,
                           uint32_t clockwise_quarter_turns, float* turned) {
  const uint32_t side = QX_ORIENT_INPUT_SIDE_PIXELS;
  const uint32_t last = side - 1;
  const size_t plane_floats = (size_t)side * side;
  for(uint32_t plane = 0; plane < QX_ORIENT_INPUT_PLANES; plane++) {
    const float* from = planes + plane * plane_floats;
    float* to = turned + plane * plane_floats;
    for(uint32_t y = 0; y < side; y++) {
      for(uint32_t x = 0; x < side; x++) {
        uint32_t turns = clockwise_quarter_turns % QX_ORIENT_CLASSES;
        uint32_t source_y = y, source_x = x;
        if(turns == 1) {
          source_y = last - x;
          source_x = y;
        } else if(turns == 2) {
          source_y = last - y;
          source_x = last - x;
        } else if(turns == 3) {
          source_y = x;
          source_x = last - y;
        }
        to[(size_t)y * side + x] = from[(size_t)source_y * side + source_x];
      }
    }
  }
}

void qx_orient_vote(
  const float logits_by_turn_then_class[QX_ORIENT_CLASSES * QX_ORIENT_CLASSES],
  float probabilities[QX_ORIENT_CLASSES]) {
  double averaged[QX_ORIENT_CLASSES];
  double largest = -HUGE_VAL;
  for(int32_t k = 0; k < QX_ORIENT_CLASSES; k++) {
    double sum = 0;
    for(int32_t turns = 0; turns < QX_ORIENT_CLASSES; turns++) {
      int32_t realigned = (k - turns + QX_ORIENT_CLASSES) % QX_ORIENT_CLASSES;
      sum += logits_by_turn_then_class[turns * QX_ORIENT_CLASSES + realigned];
    }
    averaged[k] = sum / QX_ORIENT_CLASSES;
    if(averaged[k] > largest) largest = averaged[k];
  }
  double total = 0;
  for(int32_t k = 0; k < QX_ORIENT_CLASSES; k++) {
    averaged[k] = exp(averaged[k] - largest);
    total += averaged[k];
  }
  for(int32_t k = 0; k < QX_ORIENT_CLASSES; k++) {
    probabilities[k] = (float)(averaged[k] / total);
  }
}
