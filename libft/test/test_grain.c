/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_sharpness.h"
#include "test/ftest.h"

#define LINES 200
#define PX 300
#define CALIBRATION_LINES_EACH 100
#define DARK_RAW 300
#define WHITE_RAW 5000

static uint32_t g_seed = 77;

static double uniform(void) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return ((double)(g_seed >> 8) + 0.5) / 16777216.0;
}

static double normal(void) {
  return sqrt(-2 * log(uniform())) * cos(6.283185307179586 * uniform());
}

static float t[LINES * PX * 3], blurred[LINES * PX * 3];
static float dark_pairs[PX], white_pairs[PX];
static uint8_t keep[LINES * PX];
static uint16_t cal[2 * CALIBRATION_LINES_EACH * PX * 3];
static const double mean = 0.2, grain = 0.01, noise = 0.004;
static double grain_score;

static void set_pair_noise_of_independent_pixels(double noise_sigma_t) {
  for(int x = 0; x < PX; x++) {
    dark_pairs[x] = white_pairs[x] = (float)(2 * noise_sigma_t * noise_sigma_t);
  }
}

static void make_calibration_with_pixel_noise_and_white_flicker(
  double sigma, double flicker_shared_by_the_line) {
  for(int line = 0; line < 2 * CALIBRATION_LINES_EACH; line++) {
    int is_white = line >= CALIBRATION_LINES_EACH;
    double shared = is_white ? flicker_shared_by_the_line * normal() : 0;
    for(int x = 0; x < PX; x++) {
      for(int c = 0; c < 3; c++) {
        double v =
          (is_white ? WHITE_RAW : DARK_RAW) + shared + sigma * normal();
        cal[(line * PX + x) * 3 + c] = (uint16_t)(v + 0.5);
      }
    }
  }
}

static void test_grain_under_sensor_noise_scores_sqrt2_grain_over_mean(void) {
  for(int i = 0; i < LINES * PX; i++) {
    t[i * 3 + 1] = (float)(mean + grain * normal() + noise * normal());
  }
  grain_score =
    ft_measure_grain_sharpness(t, LINES, PX, dark_pairs, white_pairs, NULL);
  CHECK_NEAR(grain_score, sqrt(2) * grain / mean,
             0.04 * sqrt(2) * grain / mean);
}

static void test_2x2_box_blur_scores_lower(void) {
  memcpy(blurred, t, sizeof t);
  for(int y = 0; y + 1 < LINES; y++) {
    for(int x = 0; x + 1 < PX; x++) {
      int at = (y * PX + x) * 3 + 1;
      blurred[at] =
        (t[at] + t[at + 3] + t[at + PX * 3] + t[at + PX * 3 + 3]) / 4;
    }
  }
  CHECK(ft_measure_grain_sharpness(blurred, LINES, PX, dark_pairs, white_pairs,
                                   NULL) < 0.8 * grain_score);
}

static void test_sensor_noise_alone_scores_about_0(void) {
  for(int i = 0; i < LINES * PX; i++) {
    t[i * 3 + 1] = (float)(mean + noise * normal());
  }
  CHECK(ft_measure_grain_sharpness(t, LINES, PX, dark_pairs, white_pairs,
                                   NULL) < 0.1 * grain_score);
}

static void test_too_few_kept_pairs_score_nan(void) {
  memset(keep, 0, sizeof keep);
  keep[0] = keep[1] = 1;
  CHECK(isnan(
    ft_measure_grain_sharpness(t, LINES, PX, dark_pairs, white_pairs, keep)));
}

static void test_calibration_pair_noise_leaves_out_the_shared_flicker(void) {
  const double sigma = 6.0, span = WHITE_RAW - DARK_RAW;
  static float dark_pair_noise[PX], white_pair_noise[PX];
  static float dark_ref[PX * 3], white_ref[PX * 3];
  ft_err error;
  make_calibration_with_pixel_noise_and_white_flicker(sigma, 40.0);
  CHECK(ft_split_calibration(cal, 200, PX, dark_ref, white_ref, &error) == 0);
  CHECK(ft_measure_neighbour_difference_noise(cal, 200, PX, 1, dark_ref,
                                              white_ref, dark_pair_noise,
                                              white_pair_noise, &error) == 0);
  double expect = 2 * sigma * sigma / (span * span), dark_sum = 0,
         white_sum = 0;
  for(int x = 0; x + 1 < PX; x++) {
    dark_sum += dark_pair_noise[x];
    white_sum += white_pair_noise[x];
  }
  CHECK_NEAR(dark_sum / (PX - 1), expect, 0.1 * expect);
  CHECK_NEAR(white_sum / (PX - 1), expect, 0.1 * expect);
  CHECK(dark_pair_noise[PX - 1] == 0 && white_pair_noise[PX - 1] == 0);
  CHECK(ft_measure_neighbour_difference_noise(cal, 200, PX, 3, dark_ref,
                                              white_ref, dark_pair_noise,
                                              white_pair_noise, &error) == -1);
}

static uint8_t keep_at(int line, int column) {
  return keep[line * PX + column];
}

static void test_base_mask_keeps_base_away_from_holes_marks_and_edges(void) {
  const int hole_first_column = 40, hole_end_column = 60;
  const int hole_first_line = 50, hole_end_line = 90;
  const int mark_first_column = 200, mark_end_column = 210;
  const int masked_end_column = 250;
  for(int y = 0; y < LINES; y++) {
    for(int x = 0; x < PX; x++) {
      double v = 0.2 + 0.005 * normal();
      if(x >= hole_first_column &&
         x < hole_end_column &&
         y >= hole_first_line &&
         y < hole_end_line) {
        v = 0.9;
      }
      if(x >= mark_first_column && x < mark_end_column) v = 0.05;
      t[(y * PX + x) * 3 + 1] = (float)v;
    }
  }
  memset(keep, 0, sizeof keep);
  uint32_t marked =
    ft_mark_base_pixels(t, LINES, PX, 0, masked_end_column, keep);
  CHECK(marked > 0);
  CHECK(keep_at(70, 50) == 0);
  CHECK(keep_at(70, hole_end_column + FT_BASE_ERODE_PIXELS - 1) == 0);
  CHECK(keep_at(70, hole_end_column + FT_BASE_ERODE_PIXELS + 1) == 1);
  CHECK(keep_at(120, 205) == 0);
  CHECK(keep_at(120, 260) == 0);
  CHECK(keep_at(120, 120) == 1);
  CHECK(keep_at(0, 120) == 0);
}

static void test_mean_at_or_below_0_scores_nan(void) {
  static float dark[LINES * PX * 3];
  CHECK(isnan(ft_measure_grain_sharpness(dark, LINES, PX, dark_pairs,
                                         white_pairs, NULL)));
}

static void test_pair_noise_moves_from_dark_to_white_with_the_light(void) {
  static float bright[LINES * PX * 3];
  static float no_noise[PX], pair_noise[PX];
  for(int x = 0; x < PX; x++) {
    no_noise[x] = 0;
    pair_noise[x] = (float)(2 * noise * noise);
  }
  for(int i = 0; i < LINES * PX; i++) {
    bright[i * 3 + 1] = (float)(1.0 + noise * normal());
  }
  double white_noise_score =
    ft_measure_grain_sharpness(bright, LINES, PX, no_noise, pair_noise, NULL);
  double dark_noise_score =
    ft_measure_grain_sharpness(bright, LINES, PX, pair_noise, no_noise, NULL);
  CHECK(white_noise_score < 0.2 * dark_noise_score);
}

int main(void) {
  set_pair_noise_of_independent_pixels(noise);
  test_grain_under_sensor_noise_scores_sqrt2_grain_over_mean();
  test_2x2_box_blur_scores_lower();
  test_sensor_noise_alone_scores_about_0();
  test_too_few_kept_pairs_score_nan();
  test_calibration_pair_noise_leaves_out_the_shared_flicker();
  test_base_mask_keeps_base_away_from_holes_marks_and_edges();
  test_mean_at_or_below_0_scores_nan();
  test_pair_noise_moves_from_dark_to_white_with_the_light();
  return TEST_DONE();
}
