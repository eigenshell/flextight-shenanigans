/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_sha256.h"
#include "qx_dust_model.h"
#include "test/ftest.h"

#define DUST_BIN_FROM_ENGINE_DIRECTORY "../www/dust.bin"

static const uint32_t MEASURED_CHANNELS[] = {16, 32, 48, 48, 48};

static uint8_t* read_whole_file_malloced(const char* path,
                                         size_t* length_bytes) {
  FILE* file = fopen(path, "rb");
  CHECK(file != NULL);
  fseek(file, 0, SEEK_END);
  long size = ftell(file);
  fseek(file, 0, SEEK_SET);
  uint8_t* bytes = malloc((size_t)size);
  CHECK(bytes != NULL && fread(bytes, 1, (size_t)size, file) == (size_t)size);
  fclose(file);
  *length_bytes = (size_t)size;
  return bytes;
}

static void test_the_measured_network_reads_and_lays_out(void) {
  size_t length = 0;
  uint8_t* bytes =
    read_whole_file_malloced(DUST_BIN_FROM_ENGINE_DIRECTORY, &length);
  qx_dust_model model;
  ft_err error;
  CHECK(qx_dust_model_read(bytes, length, &model, &error) == 0);
  CHECK(memcmp(model.channels_per_level, MEASURED_CHANNELS,
               sizeof MEASURED_CHANNELS) == 0);
  CHECK(model.conv_shapes[0].output_channels == 16 &&
        model.conv_shapes[0].input_channels == QX_DUST_INPUT_PLANES);
  CHECK(model.conv_shapes[QX_DUST_CONVS - 1].output_channels == 3);
  CHECK(model.conv_shapes[QX_DUST_CONVS - 1].kernel_side == 1);
  CHECK(model.weights_offset_floats[QX_DUST_CONVS - 1] == 301200);
  CHECK(model.biases_offset_floats[QX_DUST_CONVS - 1] == 301248);
  CHECK(model.conv_shapes[0].input_channels == 7 &&
        model.conv_shapes[0].kernel_side == 3);
  CHECK(qx_dust_ellipse_bits_row_major(0) == 0 &&
        qx_dust_ellipse_bits_row_major(1) == 186 &&
        qx_dust_ellipse_bits_row_major(2) == 5242852);
  qx_dust_model_free(&model);
  qx_dust_model_free(&model);
  free(bytes);
}

static void test_packed_floats_are_the_old_dust_js_pack_byte_for_byte(void) {
  size_t length = 0;
  uint8_t* bytes =
    read_whole_file_malloced(DUST_BIN_FROM_ENGINE_DIRECTORY, &length);
  qx_dust_model model;
  ft_err error;
  CHECK(qx_dust_model_read(bytes, length, &model, &error) == 0);
  CHECK(model.shader_float_count == 301252);
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  ft_sha256((const uint8_t*)model.malloced_shader_weights_and_biases,
            model.shader_float_count * sizeof(float), digest);
  ft_sha256_hex(digest, hex);
  CHECK(strcmp(hex,
               "417df30e54adc120eade8cd8a7c0b949cf80e1987db84e3f97e8dc"
               "9bc8df9a21") == 0);
  qx_dust_model_free(&model);
  free(bytes);
}

static void test_one_byte_changed_is_refused_by_its_digest(void) {
  size_t length = 0;
  uint8_t* bytes =
    read_whole_file_malloced(DUST_BIN_FROM_ENGINE_DIRECTORY, &length);
  qx_dust_model model;
  ft_err error;
  bytes[length / 2] ^= 1;
  CHECK(qx_dust_model_read(bytes, length, &model, &error) == -1);
  static const char REFUSED[] =
    "dust.bin is not the dust network this page was measured with (SHA-256 ";
  CHECK(strncmp(error.message, REFUSED, sizeof REFUSED - 1) == 0);
  CHECK(strstr(error.message, "..., wants da6f2597ce03...)") != NULL);
  CHECK(model.malloced_shader_weights_and_biases == NULL);
  free(bytes);
}

static void test_convs_run_down_levels_0_to_4_then_up_3_to_0_then_a_1x1(void) {
  qx_dust_model model;
  memset(&model, 0, sizeof model);
  qx_dust_model_place_convs(MEASURED_CHANNELS, &model);
  const qx_dust_conv_shape* shapes = model.conv_shapes;
  CHECK(shapes[2].output_channels == 32 && shapes[2].input_channels == 16);
  CHECK(shapes[8].output_channels == 48 && shapes[8].input_channels == 48);
  CHECK(shapes[10].output_channels == 48 &&
        shapes[10].input_channels == 48 + 48);
  CHECK(shapes[16].output_channels == 16 &&
        shapes[16].input_channels == 32 + 16);
  CHECK(shapes[17].output_channels == 16 && shapes[17].kernel_side == 3);
  CHECK(shapes[18].output_channels == 3 &&
        shapes[18].input_channels == 16 &&
        shapes[18].kernel_side == 1);
}

static void test_every_conv_starts_on_a_whole_vec4(void) {
  static const uint32_t ODD[] = {1, 2, 3, 5, 7};
  qx_dust_model model;
  memset(&model, 0, sizeof model);
  qx_dust_model_place_convs(ODD, &model);
  CHECK(model.biases_offset_floats[0] == 64);
  for(int n = 0; n < QX_DUST_CONVS; n++) {
    CHECK(model.weights_offset_floats[n] % 4 == 0);
    CHECK(model.biases_offset_floats[n] % 4 == 0);
  }
  CHECK(model.shader_float_count % 4 == 0);
}

static void test_placing_convs_leaves_data_as_it_is(void) {
  float data[1];
  qx_dust_model model;
  memset(&model, 0, sizeof model);
  model.malloced_shader_weights_and_biases = data;
  qx_dust_model_place_convs(MEASURED_CHANNELS, &model);
  CHECK(model.malloced_shader_weights_and_biases == data);
  CHECK(model.shader_float_count == 301252);
}

static void test_offsets_are_in_floats_and_the_kernels_hold_every_tap(void) {
  qx_dust_model model;
  memset(&model, 0, sizeof model);
  qx_dust_model_place_convs(MEASURED_CHANNELS, &model);
  CHECK(model.weights_offset_floats[0] == 0 &&
        model.biases_offset_floats[0] == 1008 &&
        model.weights_offset_floats[1] == 1024);
  float taps[QX_DUST_BLUR_TAPS_MOST];
  qx_dust_kernel_span spans[QX_DUST_BLUR_COUNT];
  CHECK(qx_dust_blur_kernels(spans, taps, QX_DUST_BLUR_TAPS_MOST) ==
        33 + 13 + 9 + 33);
  CHECK(qx_dust_blur_kernels(spans, taps, 33 + 13 + 9 + 32) == 0);
  double input[64];
  CHECK(qx_dust_make_gaussian_kernel(4, input, 64) == 33);
  CHECK(taps[16] == (float)input[16]);
}

static void test_blur_kernels_follow_one_another_in_blur_order(void) {
  qx_dust_kernel_span spans[QX_DUST_BLUR_COUNT];
  float taps[QX_DUST_BLUR_TAPS_MOST];
  qx_dust_blur_kernels(spans, taps, QX_DUST_BLUR_TAPS_MOST);
  CHECK(spans[QX_DUST_BLUR_NETWORK_INPUT].first_tap_index == 0);
  CHECK(spans[QX_DUST_BLUR_NETWORK_INPUT].radius_taps == 16);
  CHECK(spans[QX_DUST_BLUR_GATE_EDGE].first_tap_index == 33);
  CHECK(spans[QX_DUST_BLUR_GATE_EDGE].radius_taps == 6);
  CHECK(spans[QX_DUST_BLUR_COLOUR_WEIGHT_EDGE].first_tap_index == 46);
  CHECK(spans[QX_DUST_BLUR_COLOUR_WEIGHT_EDGE].radius_taps == 4);
  CHECK(spans[QX_DUST_BLUR_COLOUR_SMOOTHING].first_tap_index == 55);
  CHECK(spans[QX_DUST_BLUR_COLOUR_SMOOTHING].radius_taps == 16);
}

static uint8_t* make_zero_weight_network(const uint32_t* channels_per_level,
                                         uint32_t conv_count,
                                         uint32_t odd_conv_index,
                                         uint32_t odd_conv_inputs_or_0,
                                         size_t* length_bytes) {
  qx_dust_conv_shape shapes[QX_DUST_CONVS];
  const uint32_t* widths = channels_per_level;
  size_t n = 0;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    shapes[n++] = (qx_dust_conv_shape){widths[k], k ? widths[k - 1] : 7, 3};
    shapes[n++] = (qx_dust_conv_shape){widths[k], widths[k], 3};
  }
  for(int k = QX_DUST_LEVELS - 2; k >= 0; k--) {
    shapes[n++] = (qx_dust_conv_shape){widths[k], widths[k + 1] + widths[k], 3};
    shapes[n++] = (qx_dust_conv_shape){widths[k], widths[k], 3};
  }
  shapes[n] = (qx_dust_conv_shape){3, widths[0], 1};
  if(odd_conv_inputs_or_0 > 0)
    shapes[odd_conv_index].input_channels = odd_conv_inputs_or_0;
  size_t size = 12;
  for(uint32_t c = 0; c < conv_count; c++) {
    const qx_dust_conv_shape* s = &shapes[c % QX_DUST_CONVS];
    size += 12 +
            8 * (size_t)s->output_channels +
            (size_t)s->output_channels *
              s->input_channels *
              s->kernel_side *
              s->kernel_side;
  }
  uint8_t* bytes = calloc(size, 1);
  memcpy(bytes, "FTDM", 4);
  ft_write_little_endian32(bytes + 4, 2);
  ft_write_little_endian32(bytes + 8, conv_count);
  size_t at = 12;
  for(uint32_t c = 0; c < conv_count; c++) {
    const qx_dust_conv_shape* s = &shapes[c % QX_DUST_CONVS];
    ft_write_little_endian32(bytes + at, s->output_channels);
    ft_write_little_endian32(bytes + at + 4, s->input_channels);
    ft_write_little_endian32(bytes + at + 8, s->kernel_side);
    at += 12 +
          8 * (size_t)s->output_channels +
          (size_t)s->output_channels *
            s->input_channels *
            s->kernel_side *
            s->kernel_side;
  }
  *length_bytes = size;
  return bytes;
}

static int parse_says(const uint8_t* bytes, size_t length,
                      const char* refusal_start_or_empty_when_it_fits) {
  const char* want = refusal_start_or_empty_when_it_fits;
  qx_dust_model model;
  ft_err error;
  int rc =
    qx_dust_model_read_without_digest_check(bytes, length, &model, &error);
  qx_dust_model_free(&model);
  if(want[0] == '\0') return rc == 0;
  int same = rc == -1 && strncmp(error.message, want, strlen(want)) == 0;
  if(same == 0)
    fprintf(stderr, "said \"%s\", want \"%s\"\n", error.message, want);
  return same;
}

static const uint32_t FITS[] = {16, 16, 32, 32, 32};

static void test_header_refusals(void) {
  size_t length = 0;
  uint8_t* bytes = make_zero_weight_network(FITS, QX_DUST_CONVS, 0, 0, &length);
  CHECK(parse_says(bytes, length, ""));
  CHECK(parse_says(bytes, 11, "dust.bin: not a dust network"));
  CHECK(parse_says(bytes, length - 1, "dust.bin: ends early"));
  bytes[4] = 3;
  CHECK(parse_says(bytes, length, "dust.bin: version 3, this page reads 2"));
  bytes[4] = 2;
  bytes[0] = 'X';
  CHECK(parse_says(bytes, length, "dust.bin: not a dust network"));
  free(bytes);
}

static void test_a_conv_too_many_is_refused_by_count_or_by_bytes_past(void) {
  size_t length = 0;
  uint8_t* bytes =
    make_zero_weight_network(FITS, QX_DUST_CONVS + 1, 0, 0, &length);
  CHECK(parse_says(bytes, length,
                   "dust.bin: 20 convs, a U-Net of 5 levels "
                   "has 19"));
  ft_write_little_endian32(bytes + 8, QX_DUST_CONVS);
  CHECK(parse_says(bytes, length, "dust.bin: 1148 bytes past its last conv"));
  free(bytes);
}

static void test_channels_must_be_multiples_of_16(void) {
  static const uint32_t EIGHT[] = {8, 16, 32, 32, 32};
  size_t length = 0;
  uint8_t* bytes =
    make_zero_weight_network(EIGHT, QX_DUST_CONVS, 0, 0, &length);
  CHECK(parse_says(bytes, length,
                   "dust.bin: channels 8 16 32 32 32: each a multiple of 16"));
  free(bytes);
}

static void test_a_whole_conv_of_another_input_count_is_refused(void) {
  size_t length = 0;
  uint8_t* bytes = make_zero_weight_network(FITS, QX_DUST_CONVS, 1, 9, &length);
  CHECK(parse_says(bytes, length, "dust.bin: conv 1 is 16x9x3, not 16x16x3"));
  free(bytes);
}

static size_t conv_header_at(const uint8_t* bytes, uint32_t conv_index) {
  size_t at = 12;
  for(uint32_t c = 0; c < conv_index; c++) {
    uint32_t out = ft_read_little_endian32(bytes + at);
    uint32_t in = ft_read_little_endian32(bytes + at + 4);
    uint32_t side = ft_read_little_endian32(bytes + at + 8);
    at += 12 + 8 * (size_t)out + (size_t)out * in * side * side;
  }
  return at;
}

static void put_float(uint8_t* at, float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof bits);
  ft_write_little_endian32(at, bits);
}

static void
test_3x3_weights_go_input_tap_output_the_1x1_head_output_input_biases_after(
  void) {
  size_t length = 0;
  uint8_t* bytes = make_zero_weight_network(FITS, QX_DUST_CONVS, 0, 0, &length);
  const uint32_t FIRST_OUT = 16, FIRST_IN = 7, TAPS = 9;
  size_t first = conv_header_at(bytes, 0) + 12;
  size_t first_weights = first + 4 * FIRST_OUT;
  size_t first_biases = first_weights + FIRST_OUT * FIRST_IN * TAPS;
  put_float(bytes + first + 4 * 2, 1.0f);
  bytes[first_weights + (2 * FIRST_IN + 5) * TAPS + 4] = 1;
  put_float(bytes + first_biases + 4 * 3, 0.5f);
  const uint32_t HEAD_OUT = 3, HEAD_IN = 16;
  size_t head = conv_header_at(bytes, QX_DUST_CONVS - 1) + 12;
  size_t head_weights = head + 4 * HEAD_OUT;
  size_t head_biases = head_weights + HEAD_OUT * HEAD_IN;
  put_float(bytes + head + 4 * 1, 1.0f);
  bytes[head_weights + 1 * HEAD_IN + 7] = 1;
  put_float(bytes + head_biases + 4 * 2, 0.25f);
  qx_dust_model model;
  ft_err error;
  CHECK(qx_dust_model_read_without_digest_check(bytes, length, &model,
                                                &error) == 0);
  const float* floats = model.malloced_shader_weights_and_biases;
  const float* first_shader = floats + model.weights_offset_floats[0];
  CHECK(first_shader[(5 * TAPS + 4) * FIRST_OUT + 2] == 1.0f);
  CHECK(floats[model.biases_offset_floats[0] + 3] == 0.5f);
  const float* head_shader =
    floats + model.weights_offset_floats[QX_DUST_CONVS - 1];
  CHECK(head_shader[1 * HEAD_IN + 7] == 1.0f);
  CHECK(floats[model.biases_offset_floats[QX_DUST_CONVS - 1] + 2] == 0.25f);
  size_t nonzero = 0;
  for(size_t i = 0; i < model.shader_float_count; i++)
    nonzero += floats[i] != 0;
  CHECK(nonzero == 4);
  qx_dust_model_free(&model);
  free(bytes);
}

static void test_gaussian_kernel_size_is_opencv_round_8_sigma_plus_1_made_odd(
  void) {
  double taps[64];
  CHECK(qx_dust_make_gaussian_kernel(0.5, taps, 64) == 5);
  CHECK(qx_dust_make_gaussian_kernel(0.625, taps, 64) == 7);
  CHECK(qx_dust_make_gaussian_kernel(0.6875, taps, 64) == 7);
  CHECK(qx_dust_make_gaussian_kernel(2, taps, 64) == 17);
}

static void test_gaussian_kernels_have_2_radius_plus_1_taps_summing_to_1(void) {
  double taps[64];
  CHECK(qx_dust_make_gaussian_kernel(4, taps, 64) == 33);
  CHECK(qx_dust_make_gaussian_kernel(1.5, taps, 64) == 13);
  CHECK(qx_dust_make_gaussian_kernel(1, taps, 64) == 9);
  CHECK(qx_dust_make_gaussian_kernel(4, taps, 32) == 0);
  qx_dust_make_gaussian_kernel(1.5, taps, 64);
  double sum = 0;
  for(int i = 0; i < 13; i++) sum += taps[i];
  CHECK_NEAR(sum, 1, 1e-12);
  CHECK(taps[6] > taps[5] && taps[5] == taps[7]);
}

static void test_ellipse_bits_are_opencv_morph_ellipse_empty_plus_disc(void) {
  CHECK(qx_dust_ellipse_bits_row_major(0) == 0);
  CHECK(qx_dust_ellipse_bits_row_major(1) == 186);
  CHECK(qx_dust_ellipse_bits_row_major(2) == 5242852);
}

int main(void) {
  test_the_measured_network_reads_and_lays_out();
  test_packed_floats_are_the_old_dust_js_pack_byte_for_byte();
  test_one_byte_changed_is_refused_by_its_digest();
  test_convs_run_down_levels_0_to_4_then_up_3_to_0_then_a_1x1();
  test_every_conv_starts_on_a_whole_vec4();
  test_placing_convs_leaves_data_as_it_is();
  test_offsets_are_in_floats_and_the_kernels_hold_every_tap();
  test_blur_kernels_follow_one_another_in_blur_order();
  test_header_refusals();
  test_a_conv_too_many_is_refused_by_count_or_by_bytes_past();
  test_channels_must_be_multiples_of_16();
  test_a_whole_conv_of_another_input_count_is_refused();
  test_3x3_weights_go_input_tap_output_the_1x1_head_output_input_biases_after();
  test_gaussian_kernel_size_is_opencv_round_8_sigma_plus_1_made_odd();
  test_gaussian_kernels_have_2_radius_plus_1_taps_summing_to_1();
  test_ellipse_bits_are_opencv_morph_ellipse_empty_plus_disc();
  return TEST_DONE();
}
