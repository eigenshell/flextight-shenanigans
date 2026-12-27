/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <string.h>

#include "ft_dmax.h"
#include "ft_exposure.h"
#include "ft_plan.h"
#include "test/ftest.h"

#define DARK 330.0
#define SPAN 4000.0
#define SIGMA 3.0
#define SCALE 6000.0
#define WIDTH 40
#define HEIGHT 40
#define CLEAR 0.5f
#define DENSE 0.0005f

static float pixels[WIDTH * HEIGHT * 3];
static ft_dmax_table table;

static void measure_one_row(double scale_ppi, double span) {
  memset(&table, 0, sizeof table);
  ft_dmax_measure* row = &table.rows[0];
  row->optical_scale_ppi = scale_ppi;
  for(int channel = 0; channel < 3; channel++) {
    row->mean_dark_dn[channel] = DARK;
    row->mean_white_minus_dark_dn[channel] = span;
    row->read_noise_sigma_dn[channel] = SIGMA;
    row->dmax[channel] = log10(span / SIGMA);
  }
  table.count = 1;
}

static void fill(float value) {
  for(size_t index = 0; index < sizeof pixels / sizeof pixels[0]; index++) {
    pixels[index] = value;
  }
}

static void paint(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                  int only_channel_or_minus_1, float value) {
  for(uint32_t line = y; line < y + height; line++) {
    for(uint32_t pixel = x; pixel < x + width; pixel++) {
      for(int channel = 0; channel < 3; channel++) {
        if(only_channel_or_minus_1 >= 0 && channel != only_channel_or_minus_1)
          continue;
        pixels[((size_t)line * WIDTH + pixel) * 3 + channel] = value;
      }
    }
  }
}

static ft_preview_frame whole_preview(void) {
  ft_preview_frame frame = {pixels, WIDTH, HEIGHT, 0, 0, WIDTH, HEIGHT};
  return frame;
}

static ft_exposure_advice advise(ft_preview_frame frame, double scale_ppi) {
  ft_exposure_advice advice;
  memset(&advice, 0, sizeof advice);
  ft_err error;
  CHECK(ft_advise_exposure(&frame, &table, &ft_lens_default, scale_ppi, &advice,
                           &error) == 0);
  return advice;
}

static uint32_t get_room_x100(double span, double transmittance) {
  return (uint32_t)floor(
    (FT_ADC_RAW_MAX * 0.9 - DARK) / (transmittance * span) * 100);
}

static void test_the_thinnest_film_sets_the_clip_safe_exposure(void) {
  measure_one_row(SCALE, SPAN);
  fill(DENSE);
  paint(0, 0, WIDTH, 8, -1, CLEAR);
  ft_exposure_advice advice = advise(whole_preview(), SCALE);
  for(int channel = 0; channel < 3; channel++) {
    CHECK_NEAR(advice.thinnest_transmittance[channel], CLEAR, 1e-6);
  }
  CHECK(advice.clip_safe_exposure_x100 == get_room_x100(SPAN, CLEAR));
}

static void test_a_thin_blue_channel_alone_sets_the_exposure(void) {
  measure_one_row(SCALE, SPAN);
  fill(DENSE);
  paint(0, 0, WIDTH, 8, 2, CLEAR);
  ft_exposure_advice advice = advise(whole_preview(), SCALE);
  CHECK_NEAR(advice.thinnest_transmittance[0], DENSE, 1e-6);
  CHECK_NEAR(advice.thinnest_transmittance[1], DENSE, 1e-6);
  CHECK_NEAR(advice.thinnest_transmittance[2], CLEAR, 1e-6);
  CHECK(advice.clip_safe_exposure_x100 == get_room_x100(SPAN, CLEAR));
}

static void test_a_brighter_scale_leaves_less_room(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  double light_ratio = ft_estimate_relative_light(&ft_lens_default, 3000) /
                       ft_estimate_relative_light(&ft_lens_default, SCALE);
  CHECK(light_ratio > 1);
  CHECK(advise(whole_preview(), 3000).clip_safe_exposure_x100 ==
        get_room_x100(SPAN * light_ratio, CLEAR));
}

static void test_a_frame_near_the_clip_has_no_room(void) {
  measure_one_row(SCALE, 15000);
  fill(1);
  CHECK(advise(whole_preview(), SCALE).clip_safe_exposure_x100 <=
        FT_EXPOSURE_STOCK_X100);
}

static void test_pooling_ignores_a_lone_thin_pixel_not_a_thin_patch(void) {
  measure_one_row(SCALE, SPAN);
  fill(DENSE);
  paint(5, 5, 1, 1, -1, CLEAR);
  CHECK(advise(whole_preview(), SCALE).thinnest_transmittance[0] < CLEAR / 10);
  paint(16, 16, 4, 4, -1, CLEAR);
  CHECK_NEAR(advise(whole_preview(), SCALE).thinnest_transmittance[0], CLEAR,
             1e-6);
}

static void test_only_the_frame_counts(void) {
  measure_one_row(SCALE, SPAN);
  fill(DENSE);
  paint(0, 0, WIDTH, 8, -1, CLEAR);
  ft_preview_frame below_the_thin_band = {pixels, WIDTH, HEIGHT,    0,
                                          8,      WIDTH, HEIGHT - 8};
  ft_exposure_advice advice = advise(below_the_thin_band, SCALE);
  CHECK_NEAR(advice.thinnest_transmittance[0], DENSE, 1e-6);
}

static void expect_refused(ft_preview_frame frame, const ft_dmax_table* rows,
                           double scale_ppi) {
  ft_exposure_advice advice;
  ft_err error;
  CHECK(ft_advise_exposure(&frame, rows, &ft_lens_default, scale_ppi, &advice,
                           &error) == -1);
}

static void test_bad_inputs_are_refused(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  ft_preview_frame past_the_right_edge = {pixels, WIDTH, HEIGHT, 1,
                                          0,      WIDTH, HEIGHT};
  expect_refused(past_the_right_edge, &table, SCALE);
  ft_preview_frame empty = {pixels, WIDTH, HEIGHT, 0, 0, 0, HEIGHT};
  expect_refused(empty, &table, SCALE);
  ft_preview_frame no_pixels = {NULL, WIDTH, HEIGHT, 0, 0, WIDTH, HEIGHT};
  expect_refused(no_pixels, &table, SCALE);
  ft_dmax_table nothing_measured;
  memset(&nothing_measured, 0, sizeof nothing_measured);
  expect_refused(whole_preview(), &nothing_measured, SCALE);
  expect_refused(whole_preview(), &table, 0);
  expect_refused(whole_preview(), &table, NAN);
}

int main(void) {
  test_the_thinnest_film_sets_the_clip_safe_exposure();
  test_a_thin_blue_channel_alone_sets_the_exposure();
  test_a_brighter_scale_leaves_less_room();
  test_a_frame_near_the_clip_has_no_room();
  test_pooling_ignores_a_lone_thin_pixel_not_a_thin_patch();
  test_only_the_frame_counts();
  test_bad_inputs_are_refused();
  return TEST_DONE();
}
