/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>

#include "ft_focus.h"
#include "ft_plan.h"
#include "test/ftest.h"

#define STRIP_LINES_AT_1000_PPI 9133
#define STRIP_LINES_AT_1500_PPI 13700
#define CROP_LINES_AT_2000_PPI 1409
#define STANDARD_PREVIEW_LINES 4795
#define STANDARD_PREVIEW_BIN 12

static void test_usable_bins_keep_optics_in_1500_to_6300_largest_first(void) {
  uint32_t b[6], n;
  n = ft_find_bins_for_ppi(2000, FT_SCALE_MAX_PPI, b);
  CHECK(n == 3 && b[0] == 3 && b[1] == 2 && b[2] == 1);
  n = ft_find_bins_for_ppi(1000, FT_SCALE_MAX_PPI, b);
  CHECK(n == 4 && b[0] == 6 && b[1] == 4 && b[2] == 3 && b[3] == 2);
  n = ft_find_bins_for_ppi(525, FT_SCALE_MAX_PPI, b);
  CHECK(n == 4 && b[0] == 12 && b[3] == 3);
  n = ft_find_bins_for_ppi(3150, FT_SCALE_MAX_PPI, b);
  CHECK(n == 2 && b[0] == 2 && b[1] == 1);
  n = ft_find_bins_for_ppi(6300, FT_SCALE_MAX_PPI, b);
  CHECK(n == 1 && b[0] == 1);
  CHECK(ft_find_bins_for_ppi(6301, FT_SCALE_MAX_PPI, b) == 0);
  CHECK(ft_find_bins_for_ppi(500, FT_SCALE_MAX_PPI, b) == 0);
  CHECK(ft_find_bins_for_ppi(NAN, FT_SCALE_MAX_PPI, b) == 0);
}

static void test_the_fastest_bin_is_ft_get_bin_for_ppis(void) {
  uint32_t b[6];
  CHECK(ft_find_bins_for_ppi(2000, FT_SCALE_MAX_PPI, b) &&
        (int32_t)b[0] == ft_get_bin_for_ppi(2000, FT_SCALE_MAX_PPI));
  CHECK(ft_find_bins_for_ppi(1200, FT_SCALE_MAX_PPI, b) &&
        (int32_t)b[0] == ft_get_bin_for_ppi(1200, FT_SCALE_MAX_PPI));
  CHECK(ft_is_bin_usable(2000, 1, FT_SCALE_MAX_PPI) &&
        ft_is_bin_usable(2000, 3, FT_SCALE_MAX_PPI));
  CHECK(!ft_is_bin_usable(2000, 6, FT_SCALE_MAX_PPI) &&
        !ft_is_bin_usable(2000, 5, FT_SCALE_MAX_PPI) &&
        !ft_is_bin_usable(1000, 1, FT_SCALE_MAX_PPI));
}

static void test_light_is_1_at_6300_3_5x_at_2000_4_4x_at_1500(void) {
  CHECK_NEAR(ft_estimate_relative_light(&ft_lens_default, 6300), 1.0, 1e-12);
  CHECK_NEAR(ft_estimate_relative_light(&ft_lens_default, 2000), 3.543, 0.01);
  CHECK_NEAR(ft_estimate_relative_light(&ft_lens_default, 1500), 4.400, 0.01);
}

static void test_line_times_match_the_measured_line_floods(void) {
  CHECK_NEAR(ft_estimate_line_seconds(STRIP_LINES_AT_1000_PPI, 2), 433.5, 5);
  CHECK_NEAR(ft_estimate_line_seconds(STRIP_LINES_AT_1500_PPI, 1), 1300.7, 15);
  CHECK_NEAR(ft_estimate_line_seconds(STRIP_LINES_AT_1000_PPI, 6), 144.4, 2);
  CHECK_NEAR(ft_estimate_line_seconds(CROP_LINES_AT_2000_PPI, 1), 134.0, 2);
  CHECK_NEAR(
    ft_estimate_line_seconds(STANDARD_PREVIEW_LINES, STANDARD_PREVIEW_BIN),
    37.9, 1);
  CHECK_NEAR(ft_estimate_line_seconds(FT_CALIBRATION_LINES, 1), 24.2, 1);
  CHECK_NEAR(ft_estimate_line_seconds(FT_CALIBRATION_LINES, 3), 7.8, 0.5);
}

static void test_whole_scan_is_overhead_plus_calibration_plus_lines(void) {
  CHECK_NEAR(ft_estimate_scan_seconds(2000, 3, 36),
             FT_SCAN_HOLD_SETTLE_MOVE_SECONDS + (2834.6 + 250) * 2664 / 84000.0,
             0.5);
  CHECK(ft_estimate_scan_seconds(2000, 1, 36) >
        2.5 * ft_estimate_scan_seconds(2000, 3, 36));
}

static void test_bins_stop_at_the_ceiling(void) {
  uint32_t b[6];
  CHECK(ft_find_bins_for_ppi(1730, 3524, b) == 2 && b[0] == 2 && b[1] == 1);
  CHECK(ft_find_bins_for_ppi(2450, 3524, b) == 1 && b[0] == 1);
  CHECK(ft_find_bins_for_ppi(4000, 3524, b) == 0);
  CHECK(ft_find_bins_for_ppi(1730, 6300, b) == 3 &&
        b[0] == 3 &&
        b[1] == 2 &&
        b[2] == 1);
  CHECK(ft_get_bin_for_ppi(1730, 3524) == 2);
  CHECK(ft_get_bin_for_ppi(1730, 6300) == 3);
  for(int32_t ppi = 525; ppi <= 3524; ppi++) {
    CHECK(ft_get_bin_for_ppi(ppi, 3524) > 0);
    CHECK(ft_get_bin_for_ppi(ppi, 3524) != 12);
  }
}

int main(void) {
  test_usable_bins_keep_optics_in_1500_to_6300_largest_first();
  test_the_fastest_bin_is_ft_get_bin_for_ppis();
  test_light_is_1_at_6300_3_5x_at_2000_4_4x_at_1500();
  test_line_times_match_the_measured_line_floods();
  test_whole_scan_is_overhead_plus_calibration_plus_lines();
  test_bins_stop_at_the_ceiling();
  return TEST_DONE();
}
