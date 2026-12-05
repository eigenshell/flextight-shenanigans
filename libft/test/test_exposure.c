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

static void test_the_floor_is_the_planned_scans_dmax(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  ft_exposure_advice at_the_measured_scale = advise(whole_preview(), SCALE);
  for(int channel = 0; channel < 3; channel++) {
    CHECK_NEAR(at_the_measured_scale.floor_density[channel],
               log10(SPAN / SIGMA), 1e-9);
  }
  double light_ratio = ft_estimate_relative_light(&ft_lens_default, 3000) /
                       ft_estimate_relative_light(&ft_lens_default, SCALE);
  CHECK(light_ratio > 1);
  ft_exposure_advice at_lower_magnification = advise(whole_preview(), 3000);
  CHECK_NEAR(at_lower_magnification.floor_density[1],
             log10(SPAN * light_ratio / SIGMA), 1e-9);
}

static void test_a_thin_frame_keeps_the_stock_exposure(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  ft_exposure_advice advice = advise(whole_preview(), SCALE);
  for(int channel = 0; channel < 3; channel++) {
    CHECK(advice.share_below_wanted_snr[channel] == 0);
    CHECK_NEAR(advice.thinnest_transmittance[channel], CLEAR, 1e-6);
  }
  CHECK(advice.exposure_x100 == FT_EXPOSURE_STOCK_X100);
  double room = (FT_ADC_RAW_MAX * 0.9 - DARK) / (CLEAR * SPAN);
  CHECK(advice.clip_safe_exposure_x100 == (uint32_t)floor(room * 100));
}

static void test_a_dense_area_asks_for_the_longest_measured_exposure(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  paint(0, 0, WIDTH, 8, -1, DENSE);
  ft_exposure_advice advice = advise(whole_preview(), SCALE);
  for(int channel = 0; channel < 3; channel++) {
    CHECK_NEAR(advice.share_below_wanted_snr[channel], 0.2, 1e-9);
  }
  CHECK(advice.exposure_x100 == FT_EXPOSURE_MAX_MEASURED_LINEAR_X100);
}

static void test_a_frame_near_the_clip_stays_at_stock(void) {
  measure_one_row(SCALE, 14000);
  fill(0.95f);
  paint(0, 0, WIDTH, 8, -1, DENSE);
  ft_exposure_advice advice = advise(whole_preview(), SCALE);
  CHECK(advice.share_below_wanted_snr[0] > 0.1);
  CHECK(advice.clip_safe_exposure_x100 < FT_EXPOSURE_LEAST_WORTH_THE_TIME_X100);
  CHECK(advice.exposure_x100 == FT_EXPOSURE_STOCK_X100);
}

static void test_room_between_stock_and_the_maximum_is_used(void) {
  measure_one_row(SCALE, 8000);
  fill(0.9f);
  paint(0, 0, WIDTH, 8, -1, DENSE);
  ft_exposure_advice advice = advise(whole_preview(), SCALE);
  CHECK(advice.clip_safe_exposure_x100 >=
        FT_EXPOSURE_LEAST_WORTH_THE_TIME_X100);
  CHECK(advice.clip_safe_exposure_x100 < FT_EXPOSURE_MAX_MEASURED_LINEAR_X100);
  CHECK(advice.exposure_x100 == advice.clip_safe_exposure_x100);
}

static void test_a_dense_blue_channel_alone_is_enough(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  paint(0, 0, WIDTH, 8, 2, DENSE);
  ft_exposure_advice advice = advise(whole_preview(), SCALE);
  CHECK(advice.share_below_wanted_snr[0] == 0);
  CHECK(advice.share_below_wanted_snr[1] == 0);
  CHECK_NEAR(advice.share_below_wanted_snr[2], 0.2, 1e-9);
  CHECK(advice.exposure_x100 == FT_EXPOSURE_MAX_MEASURED_LINEAR_X100);
}

static void test_pooling_ignores_a_lone_dense_pixel_not_a_dense_patch(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  paint(5, 5, 1, 1, -1, DENSE);
  CHECK(advise(whole_preview(), SCALE).share_below_wanted_snr[0] == 0);
  paint(16, 16, 4, 4, -1, DENSE);
  CHECK_NEAR(advise(whole_preview(), SCALE).share_below_wanted_snr[0],
             1.0 / 100, 1e-9);
}

static void test_only_the_frame_counts(void) {
  measure_one_row(SCALE, SPAN);
  fill(CLEAR);
  paint(0, 0, WIDTH, 8, -1, DENSE);
  ft_preview_frame below_the_dense_band = {pixels, WIDTH, HEIGHT,    0,
                                           8,      WIDTH, HEIGHT - 8};
  ft_exposure_advice advice = advise(below_the_dense_band, SCALE);
  CHECK(advice.share_below_wanted_snr[0] == 0);
  CHECK(advice.exposure_x100 == FT_EXPOSURE_STOCK_X100);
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
  test_the_floor_is_the_planned_scans_dmax();
  test_a_thin_frame_keeps_the_stock_exposure();
  test_a_dense_area_asks_for_the_longest_measured_exposure();
  test_a_frame_near_the_clip_stays_at_stock();
  test_room_between_stock_and_the_maximum_is_used();
  test_a_dense_blue_channel_alone_is_enough();
  test_pooling_ignores_a_lone_dense_pixel_not_a_dense_patch();
  test_only_the_frame_counts();
  test_bad_inputs_are_refused();
  return TEST_DONE();
}
