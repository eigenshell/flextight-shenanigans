/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_output.h"
#include "ft_resize.h"
#include "test/ftest.h"

enum { W = 400, H = 300 };
static float in[W * H * 3], out[W * H * 3];
static double scratch_8_byte_aligned[W * H * 3 / 2];

static void test_resized_size_rounds_and_is_at_least_1(void) {
  uint32_t ow, oh;
  ft_get_resized_size(2126, 1417, 2000.0 / 2126, &ow, &oh);
  CHECK(ow == 2000 && oh == 1333);
  ft_get_resized_size(10, 10, 0.01, &ow, &oh);
  CHECK(ow == 1 && oh == 1);
}

static void test_scratch_holds_the_horizontal_pass_and_both_filters(void) {
  CHECK(ft_get_resize_scratch_bytes(W, H, 133, 100) >
        (size_t)H * 133 * 3 * sizeof(float));
}

static void test_flat_field_stays_exactly_flat_edges_included(void) {
  ft_err e;
  int x;
  for(x = 0; x < W * H * 3; x++) in[x] = 0.3f;
  CHECK(ft_resize(in, W, H, out, 133, 100, scratch_8_byte_aligned, &e) == 0);
  for(x = 0; x < 133 * 100 * 3; x++) CHECK_NEAR(out[x], 0.3, 1e-6);
}

static void test_black_white_lines_keep_their_linear_mean_0_5(void) {
  ft_err e;
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++)
      for(c = 0; c < 3; c++) in[(y * W + x) * 3 + c] = (float)((x + y) % 2);
  CHECK(ft_resize(in, W, H, out, 133, 100, scratch_8_byte_aligned, &e) == 0);
  for(y = 3; y < 97; y++)
    for(x = 3; x < 130; x++) CHECK_NEAR(out[(y * 133 + x) * 3 + 1], 0.5, 0.01);
}

static void test_same_resize_of_srgb_encoded_values_would_come_out_darker(
  void) {
  double linear_of_encoded_half =
    ft_decode_space(FT_SPACE_SRGB, out[(50 * 133 + 60) * 3]);
  CHECK(linear_of_encoded_half < 0.25);
}

static void test_linear_ramp_stays_linear_inside(void) {
  ft_err e;
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++)
      for(c = 0; c < 3; c++)
        in[(y * W + x) * 3 + c] = (float)(x + 2 * y) / (W + 2 * H);
  CHECK(ft_resize(in, W, H, out, 200, 150, scratch_8_byte_aligned, &e) == 0);
  for(y = 5; y < 145; y++)
    for(x = 5; x < 195; x++)
      CHECK_NEAR(
        out[(y * 200 + x) * 3 + 2],
        ((x + 0.5) * 2 - 0.5 + 2 * ((y + 0.5) * 2 - 0.5)) / (W + 2 * H), 1e-5);
}

static void test_channels_stay_separate(void) {
  ft_err e;
  int x;
  for(x = 0; x < W * H; x++) {
    in[3 * x] = 1;
    in[3 * x + 1] = 0;
    in[3 * x + 2] = 0.5f;
  }
  CHECK(ft_resize(in, W, H, out, 7, 5, scratch_8_byte_aligned, &e) == 0);
  for(x = 0; x < 35; x++) {
    CHECK_NEAR(out[3 * x], 1, 1e-6);
    CHECK_NEAR(out[3 * x + 1], 0, 1e-6);
    CHECK_NEAR(out[3 * x + 2], 0.5, 1e-6);
  }
}

static void test_scale_1_copies_and_upscale_or_empty_is_refused(void) {
  ft_err e;
  CHECK(ft_resize(in, W, H, out, W, H, scratch_8_byte_aligned, &e) == 0);
  CHECK(memcmp(in, out, sizeof in) == 0);
  CHECK(ft_resize(in, W, H, out, W + 1, H, scratch_8_byte_aligned, &e) == -1);
  CHECK(strstr(e.message, "upscale") != NULL);
  CHECK(ft_resize(in, W, H, out, 0, H, scratch_8_byte_aligned, &e) == -1);
}

int main(void) {
  test_resized_size_rounds_and_is_at_least_1();
  test_scratch_holds_the_horizontal_pass_and_both_filters();
  test_flat_field_stays_exactly_flat_edges_included();
  test_black_white_lines_keep_their_linear_mean_0_5();
  test_same_resize_of_srgb_encoded_values_would_come_out_darker();
  test_linear_ramp_stays_linear_inside();
  test_channels_stay_separate();
  test_scale_1_copies_and_upscale_or_empty_is_refused();
  return TEST_DONE();
}
