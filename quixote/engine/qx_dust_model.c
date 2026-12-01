/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_dust_model.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_sha256.h"
#include "ft_text.h"

#define MAGIC "FTDM"
#define MAGIC_BYTES 4
#define VERSION_OFFSET 4
#define CONV_COUNT_OFFSET 8
#define HEADER_BYTES 12
#define READABLE_MODEL_VERSION 2
#define CONV_OUTPUTS_OFFSET 0
#define CONV_INPUTS_OFFSET 4
#define CONV_KERNEL_OFFSET 8
#define CONV_HEADER_BYTES 12
#define SCALE_BYTES 4
#define BIAS_BYTES 4
#define REFUSAL_DIGEST_HEX_DIGITS 12
#define CONV_SHADER_OUTPUTS_PER_THREAD 16
#define FLOATS_PER_VEC4 4
#define TAPS_3X3 9
#define KERNEL_TAPS_MOST 64

typedef struct conv_in_file {
  qx_dust_conv_shape shape;
  size_t scales_offset_bytes;
  size_t weights_offset_bytes;
  size_t biases_offset_bytes;
} conv_in_file;

static const struct {
  const char* name;
  double sigma_pixels;
} BLUR_KERNELS[] = {
  {"input", 4},
  {"gate", 1.5},
  {"weight", 1},
  {"colour", 4},
};
#define STATIC_ASSERT(condition, name) typedef char name[(condition) ? 1 : -1]
STATIC_ASSERT(sizeof BLUR_KERNELS / sizeof BLUR_KERNELS[0] ==
                QX_DUST_BLUR_COUNT,
              blurs_are_qx_dust_blurs);

static void make_conv_shapes(const uint32_t* channels_per_level,
                             qx_dust_conv_shape* shapes) {
  size_t n = 0;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    uint32_t in = k > 0 ? channels_per_level[k - 1] : QX_DUST_INPUT_PLANES;
    shapes[n++] = (qx_dust_conv_shape){channels_per_level[k], in, 3};
    shapes[n++] =
      (qx_dust_conv_shape){channels_per_level[k], channels_per_level[k], 3};
  }
  for(int k = QX_DUST_LEVELS - 2; k >= 0; k--) {
    shapes[n++] = (qx_dust_conv_shape){
      channels_per_level[k], channels_per_level[k + 1] + channels_per_level[k],
      3};
    shapes[n++] =
      (qx_dust_conv_shape){channels_per_level[k], channels_per_level[k], 3};
  }
  shapes[n] = (qx_dust_conv_shape){3, channels_per_level[0], 1};
}

static int check_digest_is_the_measured_network(const uint8_t* bytes,
                                                size_t length, ft_err* error) {
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  ft_sha256(bytes, length, digest);
  ft_sha256_hex(digest, hex);
  if(strcmp(hex, QX_DUST_MEASURED_NETWORK_SHA256) == 0) return 0;
  return ft_fail(error,
                 "dust.bin is not the dust network this page was measured "
                 "with (SHA-256 %.*s..., wants %.*s...)",
                 REFUSAL_DIGEST_HEX_DIGITS, hex, REFUSAL_DIGEST_HEX_DIGITS,
                 QX_DUST_MEASURED_NETWORK_SHA256);
}

static double weight_bytes_without_overflow(const qx_dust_conv_shape* shape) {
  double out = shape->output_channels;
  return out * shape->input_channels * shape->kernel_side * shape->kernel_side;
}

static int find_convs_that_fit_the_file(const uint8_t* bytes, size_t length,
                                        uint32_t count,
                                        conv_in_file** malloced_convs,
                                        ft_err* error) {
  *malloced_convs = malloc((count > 0 ? count : 1) * sizeof **malloced_convs);
  if(*malloced_convs == NULL) return ft_fail(error, "out of memory");
  size_t at = HEADER_BYTES;
  for(uint32_t n = 0; n < count; n++) {
    if(at + CONV_HEADER_BYTES > length)
      return ft_fail(error, "dust.bin: ends early");
    conv_in_file* place = &(*malloced_convs)[n];
    place->shape.output_channels =
      ft_read_little_endian32(bytes + at + CONV_OUTPUTS_OFFSET);
    place->shape.input_channels =
      ft_read_little_endian32(bytes + at + CONV_INPUTS_OFFSET);
    place->shape.kernel_side =
      ft_read_little_endian32(bytes + at + CONV_KERNEL_OFFSET);
    at += CONV_HEADER_BYTES;
    double out = place->shape.output_channels;
    double weight_bytes = weight_bytes_without_overflow(&place->shape);
    double conv_end_bytes_without_overflow =
      (double)at + (SCALE_BYTES + BIAS_BYTES) * out + weight_bytes;
    if(conv_end_bytes_without_overflow > (double)length)
      return ft_fail(error, "dust.bin: ends early");
    place->scales_offset_bytes = at;
    place->weights_offset_bytes =
      at + SCALE_BYTES * (size_t)place->shape.output_channels;
    place->biases_offset_bytes =
      place->weights_offset_bytes + (size_t)weight_bytes;
    at = place->biases_offset_bytes +
         BIAS_BYTES * (size_t)place->shape.output_channels;
  }
  if(at != length) {
    return ft_fail(error, "dust.bin: %zu bytes past its last conv",
                   length - at);
  }
  return 0;
}

static int check_shapes_against_the_unet(const conv_in_file* convs,
                                         uint32_t count, qx_dust_model* model,
                                         ft_err* error) {
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    uint32_t first_conv_of_level = QX_DUST_CONVS_PER_BLOCK * (uint32_t)k;
    model->channels_per_level[k] =
      first_conv_of_level < count
        ? convs[first_conv_of_level].shape.output_channels
        : 0;
  }
  make_conv_shapes(model->channels_per_level, model->conv_shapes);
  if(count != QX_DUST_CONVS) {
    return ft_fail(error, "dust.bin: %u convs, a U-Net of %d levels has %d",
                   (unsigned)count, QX_DUST_LEVELS, QX_DUST_CONVS);
  }
  for(uint32_t n = 0; n < count; n++) {
    const qx_dust_conv_shape* is = &convs[n].shape;
    const qx_dust_conv_shape* want = &model->conv_shapes[n];
    if(is->output_channels != want->output_channels ||
       is->input_channels != want->input_channels ||
       is->kernel_side != want->kernel_side) {
      return ft_fail(
        error, "dust.bin: conv %u is %ux%ux%u, not %ux%ux%u", (unsigned)n,
        (unsigned)is->output_channels, (unsigned)is->input_channels,
        (unsigned)is->kernel_side, (unsigned)want->output_channels,
        (unsigned)want->input_channels, (unsigned)want->kernel_side);
    }
  }
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    if(model->channels_per_level[k] % CONV_SHADER_OUTPUTS_PER_THREAD == 0)
      continue;
    return ft_fail(error,
                   "dust.bin: channels %u %u %u %u %u: each a multiple "
                   "of 16",
                   (unsigned)model->channels_per_level[0],
                   (unsigned)model->channels_per_level[1],
                   (unsigned)model->channels_per_level[2],
                   (unsigned)model->channels_per_level[3],
                   (unsigned)model->channels_per_level[4]);
  }
  return 0;
}

static float float32_with_bits(uint32_t bits) {
  float value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

static float read_float(const uint8_t* at) {
  return float32_with_bits(ft_read_little_endian32(at));
}

static size_t round_up_to_whole_vec4s(size_t float_count) {
  return (float_count + FLOATS_PER_VEC4 - 1) /
         FLOATS_PER_VEC4 *
         FLOATS_PER_VEC4;
}

static size_t input_tap_output_index(uint32_t input, uint32_t tap,
                                     uint32_t output, uint32_t output_count) {
  return ((size_t)input * TAPS_3X3 + tap) * output_count + output;
}

static void unpack_weights_into_shader_layout(const uint8_t* bytes,
                                              const conv_in_file* convs,
                                              qx_dust_model* model) {
  for(size_t n = 0; n < QX_DUST_CONVS; n++) {
    const conv_in_file* place = &convs[n];
    uint32_t out = place->shape.output_channels;
    uint32_t in = place->shape.input_channels;
    uint32_t taps = place->shape.kernel_side * place->shape.kernel_side;
    float* weights = model->malloced_shader_weights_and_biases +
                     model->weights_offset_floats[n];
    for(uint32_t o = 0; o < out; o++) {
      double scale = read_float(
        bytes + place->scales_offset_bytes + SCALE_BYTES * (size_t)o);
      for(uint32_t i = 0; i < in; i++) {
        for(uint32_t q = 0; q < taps; q++) {
          size_t file_index = ((size_t)o * in + i) * taps + q;
          int8_t stored =
            (int8_t)bytes[place->weights_offset_bytes + file_index];
          float weight = (float)(stored * scale);
          size_t shader_index = taps == TAPS_3X3
                                  ? input_tap_output_index(i, q, o, out)
                                  : file_index;
          weights[shader_index] = weight;
        }
      }
    }
    float* biases = model->malloced_shader_weights_and_biases +
                    model->biases_offset_floats[n];
    for(uint32_t o = 0; o < out; o++) {
      biases[o] =
        read_float(bytes + place->biases_offset_bytes + BIAS_BYTES * (size_t)o);
    }
  }
}

int qx_dust_model_read(const uint8_t* file_bytes, size_t file_length_bytes,
                       qx_dust_model* model, ft_err* error) {
  memset(model, 0, sizeof *model);
  if(check_digest_is_the_measured_network(file_bytes, file_length_bytes,
                                          error) != 0)
    return -1;
  return qx_dust_model_read_without_digest_check(file_bytes, file_length_bytes,
                                                 model, error);
}

int qx_dust_model_read_without_digest_check(const uint8_t* file_bytes,
                                            size_t file_length_bytes,
                                            qx_dust_model* model,
                                            ft_err* error) {
  memset(model, 0, sizeof *model);
  if(file_length_bytes < HEADER_BYTES ||
     memcmp(file_bytes, MAGIC, MAGIC_BYTES) != 0)
    return ft_fail(error, "dust.bin: not a dust network");
  uint32_t version = ft_read_little_endian32(file_bytes + VERSION_OFFSET);
  if(version != READABLE_MODEL_VERSION) {
    return ft_fail(error, "dust.bin: version %u, this page reads %d",
                   (unsigned)version, READABLE_MODEL_VERSION);
  }
  uint32_t count = ft_read_little_endian32(file_bytes + CONV_COUNT_OFFSET);
  conv_in_file* convs = NULL;
  if(find_convs_that_fit_the_file(file_bytes, file_length_bytes, count, &convs,
                                  error) != 0 ||
     check_shapes_against_the_unet(convs, count, model, error) != 0) {
    free(convs);
    return -1;
  }
  qx_dust_model_place_convs(model->channels_per_level, model);
  size_t used = model->shader_float_count;
  model->malloced_shader_weights_and_biases = calloc(
    used > 0 ? used : 1, sizeof *model->malloced_shader_weights_and_biases);
  if(model->malloced_shader_weights_and_biases == NULL) {
    free(convs);
    model->shader_float_count = 0;
    return ft_fail(error, "out of memory");
  }
  unpack_weights_into_shader_layout(file_bytes, convs, model);
  free(convs);
  return 0;
}

static void copy_channels_maybe_aliased(uint32_t to[QX_DUST_LEVELS],
                                        const uint32_t from[QX_DUST_LEVELS]) {
  memmove(to, from, QX_DUST_LEVELS * sizeof *to);
}

void qx_dust_model_place_convs(
  const uint32_t channels_per_level[QX_DUST_LEVELS], qx_dust_model* model) {
  copy_channels_maybe_aliased(model->channels_per_level, channels_per_level);
  make_conv_shapes(model->channels_per_level, model->conv_shapes);
  size_t used = 0;
  for(size_t n = 0; n < QX_DUST_CONVS; n++) {
    const qx_dust_conv_shape* shape = &model->conv_shapes[n];
    model->weights_offset_floats[n] = (uint32_t)used;
    used += round_up_to_whole_vec4s((size_t)shape->output_channels *
                                    shape->input_channels *
                                    shape->kernel_side *
                                    shape->kernel_side);
    model->biases_offset_floats[n] = (uint32_t)used;
    used += round_up_to_whole_vec4s(shape->output_channels);
  }
  model->shader_float_count = used;
}

void qx_dust_place_blur_kernels(qx_dust_kernel_span spans[QX_DUST_BLUR_COUNT]) {
  double kernel[KERNEL_TAPS_MOST];
  uint32_t at = 0;
  for(int blur = 0; blur < QX_DUST_BLUR_COUNT; blur++) {
    size_t taps_at_most_kernel_taps_most = qx_dust_make_gaussian_kernel(
      BLUR_KERNELS[blur].sigma_pixels, kernel, KERNEL_TAPS_MOST);
    uint32_t count = (uint32_t)taps_at_most_kernel_taps_most;
    spans[blur].first_tap_index = at;
    spans[blur].radius_taps = count >> 1;
    at += count;
  }
}

void qx_dust_model_free(qx_dust_model* model) {
  free(model->malloced_shader_weights_and_biases);
  model->malloced_shader_weights_and_biases = NULL;
  model->shader_float_count = 0;
}

static double js_math_round(double value) { return floor(value + 0.5); }

static double sum_in_order(const double* values, size_t count) {
  double sum = 0;
  for(size_t i = 0; i < count; i++) sum += values[i];
  return sum;
}

size_t qx_dust_make_gaussian_kernel(double sigma_pixels, double* taps,
                                    size_t tap_capacity) {
  long odd_tap_count = (long)js_math_round(sigma_pixels * 8 + 1) | 1;
  long radius = odd_tap_count >> 1;
  size_t count = (size_t)(2 * radius + 1);
  if(count > tap_capacity) return 0;
  for(long i = -radius; i <= radius; i++) {
    double tap =
      exp((-(double)i * (double)i) / (2 * sigma_pixels * sigma_pixels));
    taps[i + radius] = tap;
  }
  double sum = sum_in_order(taps, count);
  for(size_t i = 0; i < count; i++) taps[i] /= sum;
  return count;
}

uint32_t qx_dust_ellipse_bits_row_major(int32_t radius_0_to_2) {
  int32_t r = radius_0_to_2;
  if(r <= 0) return 0;
  uint32_t bits = 0;
  int32_t side = 2 * r + 1;
  for(int32_t y = 0; y < side; y++) {
    int32_t dy = y - r;
    double half = (double)r * sqrt((double)(r * r - dy * dy) / (r * r));
    int32_t dx = (int32_t)js_math_round(half);
    int32_t from = r - dx > 0 ? r - dx : 0;
    int32_t to = r + dx + 1 < side ? r + dx + 1 : side;
    for(int32_t x = from; x < to; x++) bits |= 1u << (y * side + x);
  }
  return bits;
}

static void write_layout(const qx_dust_model* model, ft_text_buffer* buffer) {
  ft_append_text(buffer, "{\"widths\":[");
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    ft_append_format(buffer, "%s%u", k ? "," : "",
                     (unsigned)model->channels_per_level[k]);
  }
  ft_append_text(buffer, "],\"shapes\":[");
  for(int n = 0; n < QX_DUST_CONVS; n++) {
    const qx_dust_conv_shape* s = &model->conv_shapes[n];
    ft_append_format(buffer, "%s[%u,%u,%u]", n ? "," : "",
                     (unsigned)s->output_channels, (unsigned)s->input_channels,
                     (unsigned)s->kernel_side);
  }
  ft_append_text(buffer, "],\"at\":[");
  for(int n = 0; n < QX_DUST_CONVS; n++) {
    ft_append_format(buffer, "%s{\"w\":%u,\"b\":%u}", n ? "," : "",
                     (unsigned)model->weights_offset_floats[n],
                     (unsigned)model->biases_offset_floats[n]);
  }
  ft_append_text(buffer, "],\"kernels\":[");
  double taps[KERNEL_TAPS_MOST];
  size_t at = 0;
  char k0[256];
  ft_text_buffer starts = {k0, sizeof k0, 0};
  for(size_t b = 0; b < sizeof BLUR_KERNELS / sizeof BLUR_KERNELS[0]; b++) {
    size_t count = qx_dust_make_gaussian_kernel(BLUR_KERNELS[b].sigma_pixels,
                                                taps, KERNEL_TAPS_MOST);
    for(size_t i = 0; i < count; i++) {
      ft_append_format(buffer, "%s%.17g", at + i ? "," : "", taps[i]);
    }
    ft_append_format(&starts, "%s\"%s\":{\"at\":%zu,\"r\":%zu}", b ? "," : "",
                     BLUR_KERNELS[b].name, at, count >> 1);
    at += count;
  }
  ft_append_format(buffer, "],\"k0\":{%s},\"ellipse\":[%u,%u,%u]}", k0,
                   (unsigned)qx_dust_ellipse_bits_row_major(0),
                   (unsigned)qx_dust_ellipse_bits_row_major(1),
                   (unsigned)qx_dust_ellipse_bits_row_major(2));
}

char* qx_dust_model_layout(const qx_dust_model* model) {
  ft_text_buffer counting_pass = {NULL, 0, 0};
  write_layout(model, &counting_pass);
  char* text = malloc(counting_pass.length + 1);
  if(text == NULL) return NULL;
  ft_text_buffer filling_pass = {text, counting_pass.length + 1, 0};
  write_layout(model, &filling_pass);
  return text;
}
