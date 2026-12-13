/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_endian.h"
#include "qx_orient_model.h"
#include "test/ftest.h"

#define HEADER_BYTES 20
#define LAYER_BYTES 24
#define MOST_STAND_IN_BYTES 4096

typedef struct stand_in {
  uint8_t bytes[MOST_STAND_IN_BYTES];
  size_t length;
} stand_in;

static void put_word(stand_in* file, uint32_t word) {
  ft_write_little_endian32(file->bytes + file->length, word);
  file->length += 4;
}

static void put_float(stand_in* file, float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof bits);
  put_word(file, bits);
}

static void put_layer(stand_in* file, uint32_t kind, uint32_t in, uint32_t out,
                      uint32_t kernel, uint32_t stride, uint32_t relu) {
  put_word(file, kind);
  put_word(file, in);
  put_word(file, out);
  put_word(file, kernel);
  put_word(file, stride);
  put_word(file, relu);
}

static void make_stand_in(stand_in* file, float cutoff) {
  memset(file, 0, sizeof *file);
  memcpy(file->bytes, "FTOR", 4);
  file->length = 4;
  put_word(file, 1);
  put_word(file, 256);
  put_float(file, cutoff);
  put_word(file, 4);
  put_layer(file, 1, 3, 4, 3, 2, 1);
  put_layer(file, 1, 4, 8, 1, 1, 0);
  put_layer(file, 2, 8, 8, 0, 0, 0);
  put_layer(file, 3, 8, 4, 0, 0, 0);
  uint32_t floats = 4 * 3 * 9 + 4 + 8 * 4 + 8 + 4 * 8 + 4;
  for(uint32_t n = 0; n < floats; n++) put_float(file, (float)n / 100.0f);
}

typedef struct eight_bit_layer {
  uint32_t kind;
  uint32_t inputs;
  uint32_t outputs;
  uint32_t kernel;
  uint32_t stride;
  uint32_t relu;
} eight_bit_layer;

static const eight_bit_layer EIGHT_BIT_LAYERS[] = {{1, 3, 3, 3, 2, 1},
                                                   {1, 3, 8, 1, 1, 0},
                                                   {2, 8, 8, 0, 0, 0},
                                                   {3, 8, 4, 0, 0, 0}};
#define EIGHT_BIT_LAYER_COUNT 4
#define PADDING_AFTER_THE_FIRST_CONV 3

static int8_t quantised_weight(uint32_t layer, uint32_t at) {
  return (int8_t)((int32_t)((layer * 37 + at * 11) % 255) - 127);
}

static float scale_of(uint32_t layer, uint32_t output) {
  return 0.001f * (float)(1 + layer * 5 + output);
}

static void make_eight_bit_stand_in_and_its_twin(stand_in* eight,
                                                 stand_in* twin) {
  stand_in* files[2] = {eight, twin};
  for(uint32_t f = 0; f < 2; f++) {
    memset(files[f], 0, sizeof *files[f]);
    memcpy(files[f]->bytes, "FTOR", 4);
    files[f]->length = 4;
    put_word(files[f], f == 0 ? 2 : 1);
    put_word(files[f], 256);
    put_float(files[f], 0.5f);
    put_word(files[f], EIGHT_BIT_LAYER_COUNT);
    for(uint32_t n = 0; n < EIGHT_BIT_LAYER_COUNT; n++) {
      const eight_bit_layer* l = &EIGHT_BIT_LAYERS[n];
      put_layer(files[f], l->kind, l->inputs, l->outputs, l->kernel, l->stride,
                l->relu);
    }
  }
  for(uint32_t n = 0; n < EIGHT_BIT_LAYER_COUNT; n++) {
    const eight_bit_layer* l = &EIGHT_BIT_LAYERS[n];
    if(l->kind == 2) continue;
    uint32_t taps = l->kind == 1 ? l->kernel * l->kernel : 1;
    uint32_t per_output = l->inputs * taps;
    for(uint32_t o = 0; o < l->outputs; o++) put_float(eight, scale_of(n, o));
    for(uint32_t at = 0; at < l->outputs * per_output; at++) {
      int8_t q = quantised_weight(n, at);
      eight->bytes[eight->length++] = (uint8_t)q;
      put_float(twin, (float)q * scale_of(n, at / per_output));
    }
    while(eight->length % 4 != 0) eight->bytes[eight->length++] = 0;
    for(uint32_t o = 0; o < l->outputs; o++) {
      put_float(eight, 0.25f * (float)o - 0.5f);
      put_float(twin, 0.25f * (float)o - 0.5f);
    }
  }
}

static void test_eight_bit_weights_read_as_their_float_twin(void) {
  stand_in eight, twin;
  make_eight_bit_stand_in_and_its_twin(&eight, &twin);
  qx_orient_model from_eight, from_twin;
  ft_err error = {""};
  CHECK(qx_orient_model_read_without_digest_check(eight.bytes, eight.length,
                                                  &from_eight, &error) == 0);
  CHECK(qx_orient_model_read_without_digest_check(twin.bytes, twin.length,
                                                  &from_twin, &error) == 0);
  CHECK(from_eight.float_count == from_twin.float_count);
  CHECK(from_eight.float_count == 81 + 3 + 24 + 8 + 32 + 4);
  CHECK(memcmp(from_eight.malloced_weights_and_biases,
               from_twin.malloced_weights_and_biases,
               from_eight.float_count * sizeof(float)) == 0);
  CHECK(memcmp(from_eight.layers, from_twin.layers, sizeof from_eight.layers) ==
        0);
  qx_orient_model_free(&from_eight);
  qx_orient_model_free(&from_twin);
  CHECK(qx_orient_model_read(eight.bytes, eight.length, &from_eight, &error) ==
        -1);
  CHECK(from_eight.malloced_weights_and_biases == NULL);
}

static void test_a_damaged_eight_bit_file_is_refused(void) {
  stand_in eight, twin;
  qx_orient_model model;
  ft_err error = {""};
  make_eight_bit_stand_in_and_its_twin(&eight, &twin);
  CHECK(qx_orient_model_read_without_digest_check(eight.bytes, eight.length - 4,
                                                  &model, &error) == -1);
  CHECK(strstr(error.message, "bytes of 8-bit weights") != NULL);
  CHECK(model.malloced_weights_and_biases == NULL);
  make_eight_bit_stand_in_and_its_twin(&eight, &twin);
  put_float(&eight, 1.0f);
  CHECK(qx_orient_model_read_without_digest_check(eight.bytes, eight.length,
                                                  &model, &error) == -1);
  CHECK(strstr(error.message, "bytes of 8-bit weights") != NULL);
  make_eight_bit_stand_in_and_its_twin(&eight, &twin);
  size_t first_padding =
    HEADER_BYTES + EIGHT_BIT_LAYER_COUNT * LAYER_BYTES + 3 * 4 + 81;
  eight.bytes[first_padding + PADDING_AFTER_THE_FIRST_CONV - 1] = 1;
  CHECK(qx_orient_model_read_without_digest_check(eight.bytes, eight.length,
                                                  &model, &error) == -1);
  CHECK(strstr(error.message, "padding") != NULL);
  make_eight_bit_stand_in_and_its_twin(&eight, &twin);
  eight.bytes[first_padding - 1] = 0x80;
  CHECK(qx_orient_model_read_without_digest_check(eight.bytes, eight.length,
                                                  &model, &error) == -1);
  make_eight_bit_stand_in_and_its_twin(&eight, &twin);
  put_float(&eight, 0.0f);
  memmove(
    eight.bytes + HEADER_BYTES + EIGHT_BIT_LAYER_COUNT * LAYER_BYTES + 4,
    eight.bytes + HEADER_BYTES + EIGHT_BIT_LAYER_COUNT * LAYER_BYTES,
    eight.length - 4 - HEADER_BYTES - EIGHT_BIT_LAYER_COUNT * LAYER_BYTES);
  CHECK(qx_orient_model_read_without_digest_check(eight.bytes, eight.length,
                                                  &model, &error) == -1);
  make_eight_bit_stand_in_and_its_twin(&eight, &twin);
  ft_write_little_endian32(eight.bytes + 4, 3);
  CHECK(qx_orient_model_read_without_digest_check(eight.bytes, eight.length,
                                                  &model, &error) == -1);
  CHECK(strstr(error.message, "version 3") != NULL);
}

static void test_a_stand_in_reads_its_layers_without_the_digest(void) {
  stand_in file;
  make_stand_in(&file, 0.75f);
  qx_orient_model model;
  ft_err error = {""};
  CHECK(qx_orient_model_read_without_digest_check(file.bytes, file.length,
                                                  &model, &error) == 0);
  CHECK(model.layer_count == 4);
  CHECK_NEAR(model.cutoff, 0.75, 1e-7);
  CHECK(model.layers[0].output_side_pixels == 128);
  CHECK(model.layers[1].input_side_pixels == 128);
  CHECK(model.layers[1].output_side_pixels == 128);
  CHECK(model.layers[0].is_relu && model.layers[1].is_relu == false);
  CHECK(model.layers[1].weights_offset_floats == 4 * 3 * 9 + 4);
  CHECK(model.layers[3].biases_offset_floats == model.float_count - 4);
  CHECK(model.most_activation_floats == 3 * 256 * 256);
  CHECK_NEAR(model.malloced_weights_and_biases[1], 0.01, 1e-7);
  qx_orient_model_free(&model);
}

static void test_the_product_reader_refuses_a_file_not_pinned(void) {
  stand_in file;
  make_stand_in(&file, 0.75f);
  qx_orient_model model;
  ft_err error = {""};
  CHECK(qx_orient_model_read(file.bytes, file.length, &model, &error) == -1);
  CHECK(strstr(error.message, "orient.bin is not the orientation network") ==
        error.message);
  CHECK(model.malloced_weights_and_biases == NULL);
}

static void test_a_damaged_file_is_refused(void) {
  stand_in file;
  qx_orient_model model;
  ft_err error = {""};
  make_stand_in(&file, 0.75f);
  CHECK(qx_orient_model_read_without_digest_check(file.bytes, file.length - 4,
                                                  &model, &error) == -1);
  CHECK(strstr(error.message, "bytes of weights") != NULL);
  make_stand_in(&file, 0.75f);
  file.bytes[0] = 'X';
  CHECK(qx_orient_model_read_without_digest_check(file.bytes, file.length,
                                                  &model, &error) == -1);
  make_stand_in(&file, 0.75f);
  ft_write_little_endian32(file.bytes + HEADER_BYTES + 4, 4);
  CHECK(qx_orient_model_read_without_digest_check(file.bytes, file.length,
                                                  &model, &error) == -1);
  CHECK(strstr(error.message, "conv 0") != NULL);
  make_stand_in(&file, 0.75f);
  ft_write_little_endian32(file.bytes + HEADER_BYTES + 3 * LAYER_BYTES + 8, 3);
  CHECK(qx_orient_model_read_without_digest_check(file.bytes, file.length,
                                                  &model, &error) == -1);
  make_stand_in(&file, 1.5f);
  CHECK(qx_orient_model_read_without_digest_check(file.bytes, file.length,
                                                  &model, &error) == -1);
}

static void test_the_top_class_turns_only_at_or_above_the_cutoff(void) {
  const float sure_90[] = {0.1f, 0.7f, 0.1f, 0.1f};
  const float sure_upright[] = {0.8f, 0.1f, 0.05f, 0.05f};
  const float unsure_270[] = {0.2f, 0.2f, 0.2f, 0.4f};
  CHECK(qx_orient_rotation_to_turn(sure_90, 0.6f) == 90);
  CHECK(qx_orient_rotation_to_turn(sure_90, 0.7f) == 90);
  CHECK(qx_orient_rotation_to_turn(sure_upright, 0.5f) == 0);
  CHECK(qx_orient_rotation_to_turn(unsure_270, 0.5f) == 0);
  CHECK(qx_orient_rotation_to_turn(unsure_270, 0.4f) == 270);
}

static void test_the_letterbox_centres_the_frame_on_mid_grey(void) {
  enum { WIDTH = 4, HEIGHT = 2, SIDE = QX_ORIENT_INPUT_SIDE_PIXELS };
  uint8_t rgba[WIDTH * HEIGHT * 4];
  for(int n = 0; n < WIDTH * HEIGHT; n++) {
    rgba[4 * n] = 255;
    rgba[4 * n + 1] = 0;
    rgba[4 * n + 2] = 51;
    rgba[4 * n + 3] = 9;
  }
  float* planes = malloc(3 * SIDE * SIDE * sizeof *planes);
  CHECK(planes != NULL);
  qx_orient_letterbox(rgba, WIDTH, HEIGHT, planes);
  size_t centre = (size_t)127 * SIDE + 126;
  CHECK_NEAR(planes[centre], 1.0, 1e-7);
  CHECK_NEAR(planes[SIDE * SIDE + centre], 0.0, 1e-7);
  CHECK_NEAR(planes[2 * SIDE * SIDE + centre], 0.2, 1e-7);
  CHECK_NEAR(planes[0], 0.5, 1e-7);
  CHECK_NEAR(planes[(size_t)127 * SIDE + 125], 0.5, 1e-7);
  CHECK_NEAR(planes[(size_t)129 * SIDE + 126], 0.5, 1e-7);
  free(planes);
}

static void test_a_quarter_turn_moves_each_pixel_clockwise(void) {
  enum { SIDE = QX_ORIENT_INPUT_SIDE_PIXELS, LAST = SIDE - 1 };
  size_t floats = 3 * (size_t)SIDE * SIDE;
  float* planes = calloc(floats, sizeof *planes);
  float* turned = calloc(floats, sizeof *turned);
  CHECK(planes != NULL && turned != NULL);
  planes[1] = 1.0f;
  planes[(size_t)SIDE * SIDE + 1] = 2.0f;
  qx_orient_turn_planes(planes, 1, turned);
  CHECK(turned[(size_t)1 * SIDE + LAST] == 1.0f);
  CHECK(turned[(size_t)SIDE * SIDE + (size_t)1 * SIDE + LAST] == 2.0f);
  qx_orient_turn_planes(planes, 2, turned);
  CHECK(turned[(size_t)LAST * SIDE + LAST - 1] == 1.0f);
  qx_orient_turn_planes(planes, 3, turned);
  CHECK(turned[(size_t)(LAST - 1) * SIDE] == 1.0f);
  qx_orient_turn_planes(planes, 0, turned);
  CHECK(memcmp(planes, turned, floats * sizeof *planes) == 0);
  free(planes);
  free(turned);
}

int main(void) {
  test_a_stand_in_reads_its_layers_without_the_digest();
  test_the_product_reader_refuses_a_file_not_pinned();
  test_a_damaged_file_is_refused();
  test_eight_bit_weights_read_as_their_float_twin();
  test_a_damaged_eight_bit_file_is_refused();
  test_the_top_class_turns_only_at_or_above_the_cutoff();
  test_the_letterbox_centres_the_frame_on_mid_grey();
  test_a_quarter_turn_moves_each_pixel_clockwise();
  return TEST_DONE();
}
