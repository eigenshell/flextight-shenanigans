/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ft_dmax.h"
#include "ft_plan.h"
#include "test/ftest.h"

#define DARK 330

static ft_dmax_table table = {0};
static ft_optics_limits now = {FT_CURVE_TRUSTED_MIN_SCALE_PPI, FT_SCALE_MAX_PPI,
                               &ft_lens_default, &table};
static ft_optics_limits low = {1200.0, FT_SCALE_MAX_PPI, &ft_lens_default,
                               &table};

static ft_dmax_measure make_row_green_and_blue_as_red(double scale_ppi,
                                                      double red_span,
                                                      double red_sigma) {
  ft_dmax_measure row;
  memset(&row, 0, sizeof row);
  row.optical_scale_ppi = scale_ppi;
  row.dark_lines = 185;
  row.white_lines = 53;
  for(int channel = 0; channel < 3; channel++) {
    row.mean_dark_dn[channel] = DARK;
    row.mean_white_minus_dark_dn[channel] = red_span;
    row.read_noise_sigma_dn[channel] = red_sigma;
    row.dmax[channel] = log10(red_span / red_sigma);
  }
  return row;
}

static double light_ratio(double scale, double measured_scale) {
  return ft_estimate_relative_light(&ft_lens_default, scale) /
         ft_estimate_relative_light(&ft_lens_default, measured_scale);
}

static void test_nothing_measured_gives_no_estimate_and_leaves_dmax(void) {
  const ft_dmax_measure* source = NULL;
  double d = -1;
  CHECK(!ft_estimate_dmax(&now, 2000, &d, &source) && d == -1);
  CHECK(source == NULL);
}

static void test_one_measurement_carries_its_span_by_the_light_ratio(void) {
  const ft_dmax_measure* source = NULL;
  double d = -1, d2 = -1;
  ft_dmax_measure preview = make_row_green_and_blue_as_red(6300, 3000, 3);
  ft_put_dmax_measure(&table, &preview);
  CHECK(ft_estimate_dmax(&now, 6300, &d, &source));
  CHECK_NEAR(d, log10(3000 / 3.0), 1e-12);
  CHECK(source == &table.rows[0]);
  double bin_2_is_the_most_light_in_range = 2440;
  CHECK(ft_estimate_dmax(&now, 1220, &d, NULL));
  CHECK_NEAR(
    d, log10(3000 * light_ratio(bin_2_is_the_most_light_in_range, 6300) / 3),
    1e-12);
  double bins_6_4_3_fail_2_fits = 2000;
  CHECK(ft_estimate_dmax(&now, 1000, &d, NULL));
  CHECK_NEAR(d, log10(3000 * light_ratio(bins_6_4_3_fail_2_fits, 6300) / 3),
             1e-12);
  CHECK(ft_estimate_dmax(&now, 1500, &d, NULL));
  CHECK(ft_estimate_dmax(&now, 3000, &d2, NULL));
  bool more_light_more_dmax = d > d2;
  CHECK(more_light_more_dmax);
}

static void test_a_lamp_twice_as_bright_adds_log10_2(void) {
  double d = -1, d2 = -1;
  ft_dmax_table brighter = {0};
  ft_dmax_measure bright = make_row_green_and_blue_as_red(6300, 6000, 3);
  ft_put_dmax_measure(&brighter, &bright);
  ft_optics_limits after = now;
  after.measurements = &brighter;
  CHECK(ft_estimate_dmax(&now, 3000, &d, NULL));
  CHECK(ft_estimate_dmax(&after, 3000, &d2, NULL));
  CHECK_NEAR(d2 - d, log10(2), 1e-12);
}

static void test_measurement_at_the_scale_wins_else_nearest_by_ratio(void) {
  const ft_dmax_measure* source = NULL;
  double d = -1;
  ft_dmax_measure scan = make_row_green_and_blue_as_red(2000, 11000, 3.1);
  ft_put_dmax_measure(&table, &scan);
  CHECK(ft_estimate_dmax(&now, 1000, &d, &source));
  CHECK_NEAR(d, log10(11000 / 3.1), 1e-12);
  CHECK(source->optical_scale_ppi == 2000);
  double nearer_2000_than_6300_by_ratio = 2450;
  CHECK(ft_estimate_dmax(&now, nearer_2000_than_6300_by_ratio, &d, &source));
  CHECK_NEAR(d, log10(11000 * light_ratio(2450, 2000) / 3.1), 1e-12);
  CHECK(source->optical_scale_ppi == 2000);
  CHECK(ft_estimate_dmax(&now, 5000, &d, &source));
  CHECK(source->optical_scale_ppi == 6300);
}

static void test_white_is_capped_at_the_adc_top(void) {
  double d = -1;
  ft_dmax_measure bright_scan = make_row_green_and_blue_as_red(2000, 15000, 3);
  ft_put_dmax_measure(&table, &bright_scan);
  CHECK(15000 * light_ratio(1500, 2000) > FT_ADC_RAW_MAX - DARK);
  CHECK(ft_estimate_dmax(&now, 1500, &d, NULL));
  CHECK_NEAR(d, log10((FT_ADC_RAW_MAX - DARK) / 3.0), 1e-12);
}

static void test_equally_near_rows_by_ratio_give_the_newest(void) {
  const ft_dmax_measure* source = NULL;
  double d = -1;
  ft_dmax_table pair = {0};
  ft_dmax_measure half = make_row_green_and_blue_as_red(3000, 5000, 3);
  ft_dmax_measure twice = make_row_green_and_blue_as_red(12000, 1000, 3);
  ft_put_dmax_measure(&pair, &half);
  ft_put_dmax_measure(&pair, &twice);
  ft_optics_limits on_pair = now;
  on_pair.measurements = &pair;
  CHECK(ft_estimate_dmax(&on_pair, 6000, &d, &source));
  CHECK(source->optical_scale_ppi == 12000);
}

static void test_the_limits_are_the_callers_floor_and_ceiling(void) {
  double d = -1, d2 = -1;
  CHECK(ft_estimate_dmax(&now, 1220, &d, NULL));
  CHECK(ft_estimate_dmax(&low, 1220, &d2, NULL));
  bool bin_1_under_the_lower_floor_has_more_light = d2 > d;
  CHECK(bin_1_under_the_lower_floor_has_more_light);
  low.min_optical_scale_ppi = FT_CURVE_TRUSTED_MIN_SCALE_PPI;
  low.max_optical_scale_ppi = 3000;
  CHECK(!ft_estimate_dmax(&low, 4000, &d, NULL));
}

static void test_scale_a_hair_past_the_limit_still_counts(void) {
  double d = -1;
  CHECK(ft_estimate_dmax(&now, FT_SCALE_MAX_PPI + 1e-7, &d, NULL));
  CHECK(!ft_estimate_dmax(&now, FT_SCALE_MAX_PPI + 1e-5, &d, NULL));
}

static void test_the_estimate_is_the_red_channels(void) {
  ft_dmax_table only = {0};
  ft_dmax_measure row = make_row_green_and_blue_as_red(6300, 3000, 3);
  row.mean_white_minus_dark_dn[1] = row.mean_white_minus_dark_dn[2] = 100;
  row.read_noise_sigma_dn[1] = row.read_noise_sigma_dn[2] = 50;
  ft_put_dmax_measure(&only, &row);
  ft_optics_limits limits = now;
  limits.measurements = &only;
  double d = -1;
  CHECK(ft_estimate_dmax(&limits, 6300, &d, NULL));
  CHECK_NEAR(d, log10(3000 / 3.0), 1e-12);
}

static void test_no_bin_fits_no_estimate_and_dmax_untouched(void) {
  double d = -1;
  CHECK(!ft_estimate_dmax(&now, 6301, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, 100, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, NAN, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, INFINITY, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, 0, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, -2000, &d, NULL) && d == -1);
}

static void test_no_limits_lens_or_measurements_no_estimate(void) {
  double d = -1;
  CHECK(!ft_estimate_dmax(NULL, 2000, &d, NULL) && d == -1);
  low.lens = NULL;
  CHECK(!ft_estimate_dmax(&low, 2000, &d, NULL) && d == -1);
  now.measurements = NULL;
  CHECK(!ft_estimate_dmax(&now, 2000, &d, NULL) && d == -1);
}

int main(void) {
  test_nothing_measured_gives_no_estimate_and_leaves_dmax();
  test_one_measurement_carries_its_span_by_the_light_ratio();
  test_a_lamp_twice_as_bright_adds_log10_2();
  test_measurement_at_the_scale_wins_else_nearest_by_ratio();
  test_white_is_capped_at_the_adc_top();
  test_equally_near_rows_by_ratio_give_the_newest();
  test_the_limits_are_the_callers_floor_and_ceiling();
  test_scale_a_hair_past_the_limit_still_counts();
  test_the_estimate_is_the_red_channels();
  test_no_bin_fits_no_estimate_and_dmax_untouched();
  test_no_limits_lens_or_measurements_no_estimate();
  return TEST_DONE();
}
