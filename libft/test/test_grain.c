/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_measure_grain_sharpness, ft_measure_calibration_noise and
 * ft_mark_base_pixels: grain of known spread under known sensor noise
 * scores sqrt(2) x spread / mean (the noise taken out); noise alone
 * scores ~0; a blurred copy scores lower; the calibration's pair noise
 * leaves out the flicker its lines share; the base mask keeps the base,
 * not holes, marks or their edges. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_sharpness.h"
#include "test/ftest.h"

#define LINES 200
#define PX 300

static uint32_t g_seed = 77;

static double uniform(void) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return ((double)(g_seed >> 8) + 0.5) / 16777216.0;
}

static double normal(void) {
  return sqrt(-2 * log(uniform())) * cos(6.283185307179586 * uniform());
}

/* the pair noise of independent pixels with noise_t each (2 sigma^2) */
static void pair_noise(float* dark_pairs, float* white_pairs, double noise_t) {
  for(int x = 0; x < PX; x++) {
    dark_pairs[x] = white_pairs[x] = (float)(2 * noise_t * noise_t);
  }
}

/* calibration lines: 100 dark at 300 and 100 white at 5000 raw, each
 * pixel's own noise sigma, and on the white ones a flicker shared by the
 * line's pixels */
static void make_calibration(uint16_t* cal, double sigma, double flicker) {
  for(int line = 0; line < 200; line++) {
    int is_white = line >= 100;
    double shared = is_white ? flicker * normal() : 0;
    for(int x = 0; x < PX; x++) {
      for(int c = 0; c < 3; c++) {
        double v = (is_white ? 5000 : 300) + shared + sigma * normal();
        cal[(line * PX + x) * 3 + c] = (uint16_t)(v + 0.5);
      }
    }
  }
}

int main(void) {
  static float t[LINES * PX * 3], blurred[LINES * PX * 3];
  static float dark_pairs[PX], white_pairs[PX];
  static uint8_t keep[LINES * PX];
  static uint16_t cal[200 * PX * 3];
  const double mean = 0.2, grain = 0.01, noise = 0.004;
  pair_noise(dark_pairs, white_pairs, noise);

  /* grain + sensor noise: sqrt(2) x grain / mean */
  for(int i = 0; i < LINES * PX; i++) {
    t[i * 3 + 1] = (float)(mean + grain * normal() + noise * normal());
  }
  double score =
    ft_measure_grain_sharpness(t, LINES, PX, dark_pairs, white_pairs, NULL);
  CHECK_NEAR(score, sqrt(2) * grain / mean, 0.04 * sqrt(2) * grain / mean);

  /* a 2 x 2 box blur loses grain: lower */
  memcpy(blurred, t, sizeof t);
  for(int y = 0; y + 1 < LINES; y++) {
    for(int x = 0; x + 1 < PX; x++) {
      int at = (y * PX + x) * 3 + 1;
      blurred[at] =
        (t[at] + t[at + 3] + t[at + PX * 3] + t[at + PX * 3 + 3]) / 4;
    }
  }
  CHECK(ft_measure_grain_sharpness(blurred, LINES, PX, dark_pairs, white_pairs,
                                   NULL) < 0.8 * score);

  /* sensor noise alone: ~0 */
  for(int i = 0; i < LINES * PX; i++) {
    t[i * 3 + 1] = (float)(mean + noise * normal());
  }
  CHECK(ft_measure_grain_sharpness(t, LINES, PX, dark_pairs, white_pairs,
                                   NULL) < 0.1 * score);

  /* too few kept pairs: NaN */
  memset(keep, 0, sizeof keep);
  keep[0] = keep[1] = 1;
  CHECK(isnan(
    ft_measure_grain_sharpness(t, LINES, PX, dark_pairs, white_pairs, keep)));

  /* the calibration's pair noise: 2 sigma^2 / span^2 each, the white
   * lines' flicker (shared by the line) left out */
  make_calibration(cal, 6.0, 40.0);
  static float dark_pair_noise[PX], white_pair_noise[PX];
  static float dark_ref[PX * 3], white_ref[PX * 3];
  ft_err error;
  CHECK(ft_split_calibration(cal, 200, PX, dark_ref, white_ref, &error) == 0);
  CHECK(ft_measure_calibration_noise(cal, 200, PX, 1, dark_ref, white_ref,
                                     dark_pair_noise, white_pair_noise,
                                     &error) == 0);
  double expect = 2 * 6.0 * 6.0 / (4700.0 * 4700.0), dark_sum = 0,
         white_sum = 0;
  for(int x = 0; x + 1 < PX; x++) {
    dark_sum += dark_pair_noise[x];
    white_sum += white_pair_noise[x];
  }
  CHECK_NEAR(dark_sum / (PX - 1), expect, 0.1 * expect);
  CHECK_NEAR(white_sum / (PX - 1), expect, 0.1 * expect);
  CHECK(dark_pair_noise[PX - 1] == 0 && white_pair_noise[PX - 1] == 0);
  CHECK(ft_measure_calibration_noise(cal, 200, PX, 3, dark_ref, white_ref,
                                     dark_pair_noise, white_pair_noise,
                                     &error) == -1);

  /* base 0.2 with a clear hole (0.9, columns 40..59, lines 50..89) and a
   * dark mark (0.05, columns 200..209): only base away from both */
  for(int y = 0; y < LINES; y++) {
    for(int x = 0; x < PX; x++) {
      double v = 0.2 + 0.005 * normal();
      if(x >= 40 && x < 60 && y >= 50 && y < 90) v = 0.9;
      if(x >= 200 && x < 210) v = 0.05;
      t[(y * PX + x) * 3 + 1] = (float)v;
    }
  }
  memset(keep, 0, sizeof keep);
  uint32_t marked = ft_mark_base_pixels(t, LINES, PX, 0, 250, keep);
  CHECK(marked > 0);
  /* in the hole, on its edge's 3 pixels, in the mark, past the columns */
  CHECK(keep[70 * PX + 50] == 0);
  CHECK(keep[70 * PX + 62] == 0);
  CHECK(keep[70 * PX + 64] == 1);
  CHECK(keep[120 * PX + 205] == 0);
  CHECK(keep[120 * PX + 260] == 0);
  CHECK(keep[120 * PX + 120] == 1);
  /* the image's border never stays */
  CHECK(keep[0 * PX + 120] == 0);
  return TEST_DONE();
}
