/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_scan_plan.h"
#include "ft_scan_time.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define FRAME_LONG_MM 36.0
#define FRAME_PIXELS 1890
#define DMAX_BIN 1
#define FAST_BIN 3

static const ft_line_period_setting DMAX_FRAME = {DMAX_BIN, FRAME_PIXELS};

static ft_frame_time_inputs stock_frame(uint32_t bin) {
  ft_frame_time_inputs inputs;
  inputs.output_ppi = 2000;
  inputs.bin = bin;
  inputs.along_length_mm = FRAME_LONG_MM;
  inputs.pixels_per_line = FRAME_PIXELS;
  inputs.exposure_x100 = FT_EXPOSURE_STOCK_X100;
  inputs.focus_crop_count = 0;
  inputs.holder_or_null = NULL;
  return inputs;
}

static double seconds_of(const ft_frame_time_inputs* inputs) {
  double seconds = -1;
  ft_err error;
  CHECK(ft_estimate_frame_seconds(inputs, &seconds, &error) == 0);
  return seconds;
}

static void expect_refused(const ft_frame_time_inputs* inputs,
                           const char* message_part) {
  double seconds = -1;
  ft_err error;
  error.message[0] = '\0';
  CHECK(ft_estimate_frame_seconds(inputs, &seconds, &error) == -1);
  CHECK(strstr(error.message, message_part) != NULL);
}

static void test_stock_without_focus_is_ft_estimate_scan_seconds(void) {
  const uint32_t bins[] = {1, 3};
  for(uint32_t index = 0; index < 2; index++) {
    ft_frame_time_inputs inputs = stock_frame(bins[index]);
    CHECK_NEAR(seconds_of(&inputs),
               ft_estimate_scan_seconds(2000, bins[index], FRAME_LONG_MM),
               1e-9);
  }
}

static void test_exposure_stretches_lines_and_calibration_only(void) {
  ft_frame_time_inputs inputs = stock_frame(DMAX_BIN);
  double stock = seconds_of(&inputs);
  inputs.exposure_x100 = 200;
  uint8_t byte = 0;
  CHECK(ft_find_line_period_byte_for_exposure(200, DMAX_FRAME, &byte) == 0);
  uint32_t stretch = ft_get_line_period_stretch_x10000(byte, DMAX_FRAME);
  CHECK(stretch > FT_LINE_PERIOD_STRETCH_ONE_X10000);
  CHECK_NEAR(seconds_of(&inputs) - FT_SCAN_HOLD_SETTLE_MOVE_SECONDS,
             (stock - FT_SCAN_HOLD_SETTLE_MOVE_SECONDS) * stretch / 10000.0,
             1e-9);
}

static void test_frame_and_planner_share_one_scan_time(void) {
  ft_frame_time_inputs inputs = stock_frame(DMAX_BIN);
  CHECK(ft_estimate_scan_seconds(2000, DMAX_BIN, FRAME_LONG_MM) ==
        ft_estimate_stretched_scan_seconds(2000, DMAX_BIN, FRAME_LONG_MM,
                                           FT_LINE_PERIOD_STRETCH_ONE_X10000));
  CHECK(seconds_of(&inputs) ==
        ft_estimate_scan_seconds(2000, DMAX_BIN, FRAME_LONG_MM));
  inputs.exposure_x100 = 200;
  uint8_t byte = 0;
  CHECK(ft_find_line_period_byte_for_exposure(200, DMAX_FRAME, &byte) == 0);
  uint32_t stretch = ft_get_line_period_stretch_x10000(byte, DMAX_FRAME);
  CHECK(seconds_of(&inputs) == ft_estimate_stretched_scan_seconds(
                                 2000, DMAX_BIN, FRAME_LONG_MM, stretch));
}

static void test_each_focus_crop_adds_its_seconds(void) {
  ft_frame_time_inputs inputs = stock_frame(3);
  double without = seconds_of(&inputs);
  inputs.focus_crop_count = 3;
  CHECK_NEAR(seconds_of(&inputs) - without, 3 * FT_SCAN_FOCUS_CROP_SECONDS,
             1e-9);
}

static void test_unreachable_exposure_fails(void) {
  ft_frame_time_inputs inputs = stock_frame(3);
  inputs.exposure_x100 = 225;
  inputs.pixels_per_line = 100;
  expect_refused(&inputs, "exposure");
}

static void test_fast_bin_exposure_fails_as_never_measured(void) {
  ft_frame_time_inputs inputs = stock_frame(FAST_BIN);
  inputs.exposure_x100 = 150;
  expect_refused(&inputs, "exposure");
}

static void test_bin_unusable_at_this_ppi_fails(void) {
  ft_frame_time_inputs inputs = stock_frame(3);
  inputs.output_ppi = 6300;
  expect_refused(&inputs, "bin");
}

static void test_exposure_below_stock_fails(void) {
  ft_frame_time_inputs inputs = stock_frame(3);
  inputs.exposure_x100 = 99;
  expect_refused(&inputs, "exposure");
}

static void test_bins_are_checked_against_the_holders_ceiling(void) {
  ft_frame_time_inputs inputs = stock_frame(2);
  CHECK(seconds_of(&inputs) > 0);
  inputs.holder_or_null = ft_find_holder("24x217");
  CHECK(seconds_of(&inputs) > 0);
  inputs.holder_or_null = ft_find_holder("3x6x6");
  expect_refused(&inputs, "bin 2 is not usable at 2000 ppi");
  inputs.bin = 1;
  CHECK(seconds_of(&inputs) > 0);
}

int main(void) {
  load_repo_holders();
  test_stock_without_focus_is_ft_estimate_scan_seconds();
  test_exposure_stretches_lines_and_calibration_only();
  test_frame_and_planner_share_one_scan_time();
  test_each_focus_crop_adds_its_seconds();
  test_unreachable_exposure_fails();
  test_fast_bin_exposure_fails_as_never_measured();
  test_bin_unusable_at_this_ppi_fails();
  test_exposure_below_stock_fails();
  test_bins_are_checked_against_the_holders_ceiling();
  return TEST_DONE();
}
