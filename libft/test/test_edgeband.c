/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_edgeband.h"
#include "test/ftest.h"

#define PPI_10_UM_PER_PIXEL_AND_LINE 2540

static void straight_ramp_0_1_to_0_9(double* p, uint32_t n, uint32_t start,
                                     uint32_t width) {
  for(uint32_t i = 0; i < n; i++) {
    double t = i <= start ? 0 : (double)(i - start) / width;
    p[i] = 0.1 + 0.8 * (t < 1 ? t : 1);
  }
}

static void blurred_step_at_50_3(double* p, double sigma) {
  for(uint32_t i = 0; i < 100; i++) {
    p[i] = 0.1 + 0.8 * 0.5 * (1 + erf((i - 50.3) / (sigma * sqrt(2.0))));
  }
}

static void test_straight_ramp_rise_is_0_8_of_its_width(void) {
  double p[40];
  straight_ramp_0_1_to_0_9(p, 40, 10, 10);
  CHECK_NEAR(ft_measure_edge_rise(p, 40, 10), 8.0, 1e-9);
}

static void test_gaussian_blur_rise_is_2_x_1_28155_sigma(void) {
  double p[100];
  blurred_step_at_50_3(p, 3);
  CHECK_NEAR(ft_measure_edge_rise(p, 100, 25), 7.689, 0.1);
}

static void test_sharper_blur_has_smaller_rise(void) {
  double p[100];
  blurred_step_at_50_3(p, 1.5);
  CHECK_NEAR(ft_measure_edge_rise(p, 100, 25), 3.845, 0.25);
}

static void test_darker_image_beyond_reach_keeps_the_edge_levels(void) {
  double p[60];
  straight_ramp_0_1_to_0_9(p, 60, 10, 10);
  for(uint32_t i = 35; i < 60; i++) p[i] = 0.3;
  CHECK_NEAR(ft_measure_edge_rise(p, 60, 10), 8.0, 1e-9);
}

static void test_flat_low_contrast_light_start_or_short_has_no_edge(void) {
  double p[40];
  for(uint32_t i = 0; i < 40; i++) p[i] = 0.5;
  CHECK(isnan(ft_measure_edge_rise(p, 40, 10)));
  for(uint32_t i = 0; i < 40; i++) p[i] = 0.5 + (i > 20 ? 0.02 : 0);
  CHECK(isnan(ft_measure_edge_rise(p, 40, 10)));
  for(uint32_t i = 0; i < 40; i++) p[i] = i < 30 ? 0.9 : 0.1;
  CHECK(isnan(ft_measure_edge_rise(p, 40, 10)));
  CHECK(isnan(ft_measure_edge_rise(p, 3, 5)));
}

static void line_with_left_and_right_edges(double* p, uint32_t n,
                                           uint32_t left_width,
                                           uint32_t right_width) {
  straight_ramp_0_1_to_0_9(p, n / 2, 10, left_width);
  double* q = malloc(n / 2 * sizeof *q);
  straight_ramp_0_1_to_0_9(q, n / 2, 10, right_width);
  for(uint32_t i = 0; i < n / 2; i++) p[n - 1 - i] = q[i];
  free(q);
}

static void test_long_edges_spread_is_mean_of_both(void) {
  double p[64], spread;
  line_with_left_and_right_edges(p, 64, 10, 5);
  CHECK(ft_measure_long_edges(p, 64, 20, &spread) == 2);
  CHECK_NEAR(spread, 6.0, 1e-9);
}

static void test_long_edges_with_one_flat_side_use_the_other(void) {
  double p[64], spread;
  line_with_left_and_right_edges(p, 64, 10, 5);
  for(uint32_t i = 32; i < 64; i++) p[i] = 0.9;
  CHECK(ft_measure_long_edges(p, 64, 20, &spread) == 1);
  CHECK_NEAR(spread, 8.0, 1e-9);
}

static void test_long_edges_none_found_gives_nan(void) {
  double p[64], spread;
  for(uint32_t i = 0; i < 64; i++) p[i] = 0.4;
  CHECK(ft_measure_long_edges(p, 64, 20, &spread) == 0);
  CHECK(isnan(spread));
}

static void band_of_10_12_14_16_18(ft_edgeband_history* b) {
  memset(b, 0, sizeof *b);
  for(int i = 0; i < 5; i++) ft_add_edgeband_sample(b, 10 + 2 * i);
}

static void test_band_counts_mean_and_squared_deviations_ignoring_nan(void) {
  ft_edgeband_history b;
  band_of_10_12_14_16_18(&b);
  ft_add_edgeband_sample(&b, NAN);
  CHECK(b.block_count == 5);
  CHECK_NEAR(b.mean_um, 14.0, 1e-12);
  CHECK_NEAR(b.sum_of_squared_deviations_um2, 40.0, 1e-9);
}

static void test_band_learns_below_5_strips(void) {
  ft_edgeband_history b;
  double low = 0, high = 0;
  band_of_10_12_14_16_18(&b);
  b.strip_count = 4;
  CHECK(!ft_get_edgeband_limits(&b, &low, &high));
  CHECK(ft_judge_edgeband(&b, 99.0) == FT_EDGEBAND_LEARNING);
}

static void test_band_is_mean_plus_minus_1_96_sample_sd_from_5_strips(void) {
  ft_edgeband_history b;
  double low = 0, high = 0;
  band_of_10_12_14_16_18(&b);
  b.strip_count = 5;
  CHECK(ft_get_edgeband_limits(&b, &low, &high));
  CHECK_NEAR(low, 14 - 1.959964 * sqrt(10.0), 1e-9);
  CHECK_NEAR(high, 14 + 1.959964 * sqrt(10.0), 1e-9);
  CHECK(ft_judge_edgeband(&b, 14.0) == FT_EDGEBAND_IN);
  CHECK(ft_judge_edgeband(&b, 20.1) == FT_EDGEBAND_IN);
  CHECK(ft_judge_edgeband(&b, 20.3) == FT_EDGEBAND_OUT);
  CHECK(ft_judge_edgeband(&b, 7.7) == FT_EDGEBAND_OUT);
  CHECK(ft_judge_edgeband(&b, NAN) == FT_EDGEBAND_NONE);
}

static void test_band_needs_two_blocks_however_many_strips(void) {
  ft_edgeband_history b;
  double low = 0, high = 0;
  memset(&b, 0, sizeof b);
  b.strip_count = 9;
  ft_add_edgeband_sample(&b, 5.0);
  CHECK(!ft_get_edgeband_limits(&b, &low, &high));
}

static float* rows_with_red_noise_and_green_line(uint32_t px, uint32_t n,
                                                 uint32_t left_width,
                                                 uint32_t right_width) {
  double* p = malloc(px * sizeof *p);
  float* t = malloc((size_t)px * 3 * n * sizeof *t);
  line_with_left_and_right_edges(p, px, left_width, right_width);
  for(uint32_t k = 0; k < n; k++) {
    for(uint32_t i = 0; i < px; i++) {
      float* s = t + ((size_t)k * px + i) * 3;
      s[0] = (float)((k * 7 + i) % 13) / 13;
      s[1] = (float)p[i];
      s[2] = 0;
    }
  }
  free(p);
  return t;
}

static float* rows_8_px_rise;
static float* rows_12_px_rise;

static void scan_300_then_600_lines_from_2_mm(
  ft_edge_scan* scan, const ft_edgeband_history* history_or_null) {
  ft_err e;
  CHECK(ft_begin_edge_scan(scan, 64, PPI_10_UM_PER_PIXEL_AND_LINE, 2.0,
                           history_or_null, &e) == 0);
  ft_add_edge_lines(scan, rows_8_px_rise, 300);
  CHECK(scan->count == 0);
  ft_add_edge_lines(scan, rows_12_px_rise, 600);
  CHECK(scan->count == 2);
  ft_end_edge_scan(scan);
  CHECK(scan->count == 3);
}

static void test_scan_blocks_split_at_5_mm_and_judged_against_history(void) {
  ft_edge_scan scan;
  ft_edgeband_history history = {5, 10, 80.0, 9 * 4.0};
  scan_300_then_600_lines_from_2_mm(&scan, &history);
  CHECK(scan.blocks[0].block == 0 && scan.blocks[0].lines_received == 300);
  CHECK(scan.blocks[0].edges == 2);
  CHECK_NEAR(scan.blocks[0].spread_um, 80.0, 1e-3);
  CHECK(scan.blocks[0].verdict == FT_EDGEBAND_IN);
  CHECK(scan.blocks[1].block == 1 && scan.blocks[1].lines_received == 500);
  CHECK_NEAR(scan.blocks[1].spread_um, 120.0, 1e-3);
  CHECK(scan.blocks[1].verdict == FT_EDGEBAND_OUT);
  CHECK(scan.blocks[2].block == 2 && scan.blocks[2].lines_received == 100);
  CHECK(scan.blocks[2].edges == 0);
  CHECK(scan.blocks[2].verdict == FT_EDGEBAND_NONE);
  CHECK(ft_join_edge_scan(&scan, &history, true) == 1);
  CHECK(history.block_count == 11 && history.strip_count == 6);
  CHECK_NEAR(history.mean_um, 80.0, 1e-3);
  ft_free_edge_scan(&scan);
}

static void test_without_history_every_measured_block_joins_no_new_strip(void) {
  ft_edge_scan scan;
  ft_edgeband_history fresh;
  memset(&fresh, 0, sizeof fresh);
  scan_300_then_600_lines_from_2_mm(&scan, NULL);
  CHECK(scan.blocks[0].verdict == FT_EDGEBAND_LEARNING);
  CHECK(scan.blocks[1].verdict == FT_EDGEBAND_LEARNING);
  CHECK(ft_join_edge_scan(&scan, &fresh, false) == 2);
  CHECK(fresh.block_count == 2 && fresh.strip_count == 0);
  CHECK_NEAR(fresh.mean_um, 100.0, 1e-3);
  ft_free_edge_scan(&scan);
}

static void test_begin_edge_scan_refuses_bad_arguments(void) {
  ft_edge_scan scan;
  ft_err e;
  CHECK(ft_begin_edge_scan(&scan, 4, 2540, 2.0, NULL, &e) == -1);
  CHECK(ft_begin_edge_scan(&scan, 64, 0, 2.0, NULL, &e) == -1);
  CHECK(ft_begin_edge_scan(&scan, 64, 2540, -1, NULL, &e) == -1);
}

int main(void) {
  test_straight_ramp_rise_is_0_8_of_its_width();
  test_gaussian_blur_rise_is_2_x_1_28155_sigma();
  test_sharper_blur_has_smaller_rise();
  test_darker_image_beyond_reach_keeps_the_edge_levels();
  test_flat_low_contrast_light_start_or_short_has_no_edge();
  test_long_edges_spread_is_mean_of_both();
  test_long_edges_with_one_flat_side_use_the_other();
  test_long_edges_none_found_gives_nan();
  test_band_counts_mean_and_squared_deviations_ignoring_nan();
  test_band_learns_below_5_strips();
  test_band_is_mean_plus_minus_1_96_sample_sd_from_5_strips();
  test_band_needs_two_blocks_however_many_strips();
  rows_8_px_rise = rows_with_red_noise_and_green_line(64, 300, 10, 10);
  rows_12_px_rise = rows_with_red_noise_and_green_line(64, 600, 15, 15);
  test_scan_blocks_split_at_5_mm_and_judged_against_history();
  test_without_history_every_measured_block_joins_no_new_strip();
  free(rows_8_px_rise);
  free(rows_12_px_rise);
  test_begin_edge_scan_refuses_bad_arguments();
  return TEST_DONE();
}
