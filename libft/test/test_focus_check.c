/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_focus_check: the band ratio is 16 on white noise (Haar detail
 * variance halves per level twice: sigma^2/2 over sigma^2/32), drops
 * when blurred, is NaN on a plane too small or without level-3 energy;
 * the soft test. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#include "ft_focus_check.h"
#include "test/ftest.h"

#define SIDE 256

static uint32_t g_seed = 12345;

/* uniform 0..1 (an LCG: the same plane every run) */
static float uniform(void) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return (float)(g_seed >> 8) / 16777216.0f;
}

int main(void) {
  static float noise[SIDE * SIDE], blurred[SIDE * SIDE], flat[64];
  for(int k = 0; k < SIDE * SIDE; k++) noise[k] = uniform();
  /* a 3 x 3 box blur (the edges kept) */
  for(int y = 0; y < SIDE; y++) {
    for(int x = 0; x < SIDE; x++) {
      if(x == 0 || y == 0 || x == SIDE - 1 || y == SIDE - 1) {
        blurred[y * SIDE + x] = noise[y * SIDE + x];
        continue;
      }
      float sum = 0;
      for(int dy = -1; dy <= 1; dy++) {
        for(int dx = -1; dx <= 1; dx++) sum += noise[(y + dy) * SIDE + x + dx];
      }
      blurred[y * SIDE + x] = sum / 9;
    }
  }
  double white = ft_measure_band_ratio(noise, SIDE, SIDE);
  CHECK(white > 14.5 && white < 17.5);
  double soft = ft_measure_band_ratio(blurred, SIDE, SIDE);
  CHECK(soft > 0 && soft < white / 2);
  /* under 8 x 8, or no energy at level 3: NaN */
  CHECK(isnan(ft_measure_band_ratio(noise, 7, 7)));
  for(int k = 0; k < 64; k++) flat[k] = 0.5f;
  CHECK(isnan(ft_measure_band_ratio(flat, 8, 8)));
  /* soft: under threshold x reference */
  CHECK(ft_is_focus_soft(0.5, 1.0, FT_FOCUS_CHECK_T_NR));
  CHECK(!ft_is_focus_soft(0.75, 1.0, FT_FOCUS_CHECK_T_NR));
  CHECK(!ft_is_focus_soft(NAN, 1.0, FT_FOCUS_CHECK_T_NR));
  CHECK(!ft_is_focus_soft(0.5, 0.0, FT_FOCUS_CHECK_T_NR));
  CHECK(FT_FOCUS_CHECK_T_REF == 0.8 && FT_FOCUS_CHECK_T_NR == 0.7);
  return TEST_DONE();
}
