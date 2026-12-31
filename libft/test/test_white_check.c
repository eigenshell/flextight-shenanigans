/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_noise_model.h"
#include "ft_white_check.h"
#include "test/ftest.h"

#define DARK_LINES 200
#define WHITE_LINES 40
#define LAMP_OFF_LINES 10
#define LINES (DARK_LINES + WHITE_LINES + LAMP_OFF_LINES)
#define PIXELS 200
#define ONE_PERCENT_OF_THE_PIXELS 2
#define DARK_DN 254
#define SENSOR_STOPS_NEAR_DN 15960
#define NORMAL_WHITE_DN 9363
#define NEARLY_CLIPPED_WHITE_DN 15870
#define GREEN 1
#define BLUE 2

static uint16_t burst[LINES * PIXELS * 3];

static void make_burst(uint16_t white_dn) {
  for(uint32_t line = 0; line < LINES; line++) {
    bool is_white = line >= DARK_LINES && line < DARK_LINES + WHITE_LINES;
    for(uint32_t at = 0; at < PIXELS * 3; at++)
      burst[line * PIXELS * 3 + at] = is_white ? white_dn : DARK_DN;
  }
}

static void set_white(uint32_t pixel, uint32_t channel, uint16_t even_line_dn,
                      uint16_t odd_line_dn) {
  for(uint32_t line = DARK_LINES; line < DARK_LINES + WHITE_LINES; line++) {
    burst[(line * PIXELS + pixel) * 3 + channel] =
      line % 2 == 0 ? even_line_dn : odd_line_dn;
  }
}

static bool is_clipped(void) {
  bool clipped = false;
  ft_err error = {""};
  CHECK(ft_check_white_clipped(burst, LINES, PIXELS, &clipped, &error) == 0);
  return clipped;
}

static void test_normal_and_nearly_clipped_whites_pass(void) {
  make_burst(NORMAL_WHITE_DN);
  CHECK(is_clipped() == false);
  make_burst(NEARLY_CLIPPED_WHITE_DN);
  CHECK(is_clipped() == false);
}

static void test_a_white_where_the_sensor_stops_is_clipped(void) {
  make_burst(SENSOR_STOPS_NEAR_DN);
  CHECK(is_clipped());
  make_burst(FT_WHITE_CLIPPED_FROM_MEAN_DN);
  CHECK(is_clipped());
  make_burst(FT_WHITE_CLIPPED_FROM_MEAN_DN - 1);
  CHECK(is_clipped() == false);
}

static void test_one_colour_over_one_percent_of_the_pixels_is_enough(void) {
  make_burst(NORMAL_WHITE_DN);
  for(uint32_t pixel = 0; pixel < ONE_PERCENT_OF_THE_PIXELS; pixel++)
    set_white(pixel, BLUE, SENSOR_STOPS_NEAR_DN, SENSOR_STOPS_NEAR_DN);
  CHECK(is_clipped() == false);
  set_white(PIXELS - 1, GREEN, SENSOR_STOPS_NEAR_DN, SENSOR_STOPS_NEAR_DN);
  CHECK(is_clipped() == false);
  set_white(PIXELS - 1, BLUE, SENSOR_STOPS_NEAR_DN, SENSOR_STOPS_NEAR_DN);
  CHECK(is_clipped());
}

static void test_the_mean_over_the_lines_counts_not_one_line(void) {
  make_burst(NEARLY_CLIPPED_WHITE_DN);
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++)
    set_white(pixel, BLUE, 15960, 15780);
  CHECK(is_clipped() == false);
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++)
    set_white(pixel, BLUE, 15960, 15840);
  CHECK(is_clipped());
}

static void test_the_brightest_white_leaves_out_one_percent(void) {
  make_burst(NORMAL_WHITE_DN);
  set_white(0, BLUE, 12000, 12000);
  set_white(1, BLUE, 12000, 12000);
  set_white(2, BLUE, 11000, 11002);
  uint32_t white_dn[3];
  ft_err error;
  CHECK(ft_measure_brightest_white(burst, LINES, PIXELS, white_dn, &error) ==
        0);
  CHECK(white_dn[GREEN] == NORMAL_WHITE_DN && white_dn[BLUE] == 11001);
}

static void expect_no_answer(uint32_t lines, uint32_t pixels) {
  bool clipped = false;
  ft_err error = {""};
  CHECK(ft_check_white_clipped(burst, lines, pixels, &clipped, &error) == -1);
  CHECK(clipped == false);
  CHECK(strncmp(error.message, "white check: ", 13) == 0);
}

static void test_a_calibration_without_whites_gives_no_answer(void) {
  make_burst(SENSOR_STOPS_NEAR_DN);
  expect_no_answer(0, PIXELS);
  expect_no_answer(LINES, 0);
  expect_no_answer(FT_NOISE_MAX_CALIBRATION_LINES + 1, PIXELS);
  make_burst(DARK_DN);
  expect_no_answer(LINES, PIXELS);
  make_burst(SENSOR_STOPS_NEAR_DN);
  expect_no_answer(DARK_LINES + 1, PIXELS);
}

int main(void) {
  test_normal_and_nearly_clipped_whites_pass();
  test_a_white_where_the_sensor_stops_is_clipped();
  test_one_colour_over_one_percent_of_the_pixels_is_enough();
  test_the_mean_over_the_lines_counts_not_one_line();
  test_the_brightest_white_leaves_out_one_percent();
  test_a_calibration_without_whites_gives_no_answer();
  return TEST_DONE();
}
