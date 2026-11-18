/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_edgeband (spec 2026-11-16 focus trust, rule 3): the 10-90 % edge
 * spread on synthetic edge profiles, both long edges of a line, the
 * band math (Welford, the 95 % band after 5 strips) and a scan's blocks
 * judged and joined. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_edgeband.h"
#include "test/ftest.h"

/* dark 0.1 until start, a straight rise to 0.9 over width samples, then
 * light: its 10-90 % spread is 0.8 x width */
static void ramp(double* p, uint32_t n, uint32_t start, uint32_t width) {
  for(uint32_t i = 0; i < n; i++) {
    double t = i <= start ? 0 : (double)(i - start) / width;
    p[i] = 0.1 + 0.8 * (t < 1 ? t : 1);
  }
}

static void test_rise(void) {
  double p[100];
  /* a straight ramp of 10: 10 % at 11, 90 % at 19 */
  ramp(p, 40, 10, 10);
  CHECK_NEAR(ft_measure_edge_rise(p, 40, 10), 8.0, 1e-9);
  /* a blurred step (Gaussian, sigma 3, between samples): 10-90 % is
   * 2 x 1.28155 sigma = 7.689 */
  for(uint32_t i = 0; i < 100; i++) {
    p[i] = 0.1 + 0.8 * 0.5 * (1 + erf((i - 50.3) / (3 * sqrt(2.0))));
  }
  CHECK_NEAR(ft_measure_edge_rise(p, 100, 25), 7.689, 0.1);
  /* sharper is smaller: sigma 1.5, 3.845 (sampled this coarsely the
   * straight lines between samples read it 0.2 wide) */
  for(uint32_t i = 0; i < 100; i++) {
    p[i] = 0.1 + 0.8 * 0.5 * (1 + erf((i - 50.3) / (1.5 * sqrt(2.0))));
  }
  CHECK_NEAR(ft_measure_edge_rise(p, 100, 25), 3.845, 0.25);
  /* light past the edge with darker image further in: the levels are
   * the edge's own (within reach), the rise the same */
  ramp(p, 60, 10, 10);
  for(uint32_t i = 35; i < 60; i++) p[i] = 0.3;
  CHECK_NEAR(ft_measure_edge_rise(p, 60, 10), 8.0, 1e-9);
  /* flat, too little contrast, light from the start or too short: no
   * edge */
  for(uint32_t i = 0; i < 40; i++) p[i] = 0.5;
  CHECK(isnan(ft_measure_edge_rise(p, 40, 10)));
  for(uint32_t i = 0; i < 40; i++) p[i] = 0.5 + (i > 20 ? 0.02 : 0);
  CHECK(isnan(ft_measure_edge_rise(p, 40, 10)));
  for(uint32_t i = 0; i < 40; i++) p[i] = i < 30 ? 0.9 : 0.1;
  CHECK(isnan(ft_measure_edge_rise(p, 40, 10)));
  CHECK(isnan(ft_measure_edge_rise(p, 3, 5)));
}

/* a line: dark, rise of left, light, fall of right, dark */
static void line(double* p, uint32_t n, uint32_t left, uint32_t right) {
  ramp(p, n / 2, 10, left);
  double* q = malloc(n / 2 * sizeof *q);
  ramp(q, n / 2, 10, right);
  for(uint32_t i = 0; i < n / 2; i++) p[n - 1 - i] = q[i];
  free(q);
}

static void test_long_edges(void) {
  double p[64], spread;
  /* rises of 10 and 5: 8 and 4 px, their mean 6 */
  line(p, 64, 10, 5);
  CHECK(ft_measure_long_edges(p, 64, 20, &spread) == 2);
  CHECK_NEAR(spread, 6.0, 1e-9);
  /* one side flat: the other alone */
  for(uint32_t i = 32; i < 64; i++) p[i] = 0.9;
  CHECK(ft_measure_long_edges(p, 64, 20, &spread) == 1);
  CHECK_NEAR(spread, 8.0, 1e-9);
  for(uint32_t i = 0; i < 64; i++) p[i] = 0.4;
  CHECK(ft_measure_long_edges(p, 64, 20, &spread) == 0);
  CHECK(isnan(spread));
}

static void test_band(void) {
  ft_edgeband b;
  double low = 0, high = 0;
  memset(&b, 0, sizeof b);
  /* 10, 12, 14, 16, 18: mean 14, sample variance 10 */
  for(int i = 0; i < 5; i++) ft_add_edgeband_sample(&b, 10 + 2 * i);
  ft_add_edgeband_sample(&b, NAN);
  CHECK(b.count == 5);
  CHECK_NEAR(b.mean_um, 14.0, 1e-12);
  CHECK_NEAR(b.m2, 40.0, 1e-9);
  /* fewer than 5 strips: it learns */
  b.strips = 4;
  CHECK(!ft_get_edgeband_limits(&b, &low, &high));
  CHECK(ft_judge_edgeband(&b, 99.0) == FT_EDGEBAND_LEARNING);
  /* 5 strips: 14 +- 1.959964 x sqrt(10) */
  b.strips = 5;
  CHECK(ft_get_edgeband_limits(&b, &low, &high));
  CHECK_NEAR(low, 14 - 1.959964 * sqrt(10.0), 1e-9);
  CHECK_NEAR(high, 14 + 1.959964 * sqrt(10.0), 1e-9);
  CHECK(ft_judge_edgeband(&b, 14.0) == FT_EDGEBAND_IN);
  CHECK(ft_judge_edgeband(&b, 20.1) == FT_EDGEBAND_IN);
  CHECK(ft_judge_edgeband(&b, 20.3) == FT_EDGEBAND_OUT);
  CHECK(ft_judge_edgeband(&b, 7.7) == FT_EDGEBAND_OUT);
  CHECK(ft_judge_edgeband(&b, NAN) == FT_EDGEBAND_NONE);
  /* one block is no spread, however many strips */
  memset(&b, 0, sizeof b);
  b.strips = 9;
  ft_add_edgeband_sample(&b, 5.0);
  CHECK(!ft_get_edgeband_limits(&b, &low, &high));
}

/* lines flat-fielded RGB rows of px, green as line()'s profile */
static float* rows(uint32_t px, uint32_t n, uint32_t left, uint32_t right) {
  double* p = malloc(px * sizeof *p);
  float* t = malloc((size_t)px * 3 * n * sizeof *t);
  line(p, px, left, right);
  for(uint32_t k = 0; k < n; k++) {
    for(uint32_t i = 0; i < px; i++) {
      float* s = t + ((size_t)k * px + i) * 3;
      /* red and blue not read: noise there changes nothing */
      s[0] = (float)((k * 7 + i) % 13) / 13;
      s[1] = (float)p[i];
      s[2] = 0;
    }
  }
  free(p);
  return t;
}

static void test_scan(void) {
  ft_edge_scan scan;
  ft_err e;
  /* 2540 ppi: 10 um a pixel, 0.01 mm a line; from 2.0 mm: block 0 gets
   * 300 lines (3 mm), block 1 500, block 2 100 (1 mm: not measured) */
  ft_edgeband history = {5, 10, 80.0, 9 * 4.0};
  CHECK(ft_begin_edge_scan(&scan, 64, 2540, 2.0, &history, &e) == 0);
  float* a = rows(64, 300, 10, 10);
  float* b = rows(64, 600, 15, 15);
  ft_add_edge_lines(&scan, a, 300);
  CHECK(scan.count == 0);
  ft_add_edge_lines(&scan, b, 600);
  CHECK(scan.count == 2);
  ft_end_edge_scan(&scan);
  CHECK(scan.count == 3);
  /* block 0: 8 px = 80 um, in the band (80 +- 1.96 x 2) */
  CHECK(scan.blocks[0].block == 0 && scan.blocks[0].lines == 300);
  CHECK(scan.blocks[0].edges == 2);
  CHECK_NEAR(scan.blocks[0].spread_um, 80.0, 1e-3);
  CHECK(scan.blocks[0].verdict == FT_EDGEBAND_IN);
  /* block 1: 12 px = 120 um, out */
  CHECK(scan.blocks[1].block == 1 && scan.blocks[1].lines == 500);
  CHECK_NEAR(scan.blocks[1].spread_um, 120.0, 1e-3);
  CHECK(scan.blocks[1].verdict == FT_EDGEBAND_OUT);
  /* block 2: too few lines */
  CHECK(scan.blocks[2].block == 2 && scan.blocks[2].lines == 100);
  CHECK(scan.blocks[2].edges == 0);
  CHECK(scan.blocks[2].verdict == FT_EDGEBAND_NONE);
  /* joined: block 0 alone; a new strip counted */
  CHECK(ft_join_edge_scan(&scan, &history, true) == 1);
  CHECK(history.count == 11 && history.strips == 6);
  CHECK_NEAR(history.mean_um, 80.0, 1e-3);
  ft_free_edge_scan(&scan);

  /* no history yet: every measured block learns and joins; the strip's
   * second scan adds no strip */
  ft_edgeband fresh;
  memset(&fresh, 0, sizeof fresh);
  CHECK(ft_begin_edge_scan(&scan, 64, 2540, 2.0, NULL, &e) == 0);
  ft_add_edge_lines(&scan, a, 300);
  ft_add_edge_lines(&scan, b, 600);
  ft_end_edge_scan(&scan);
  CHECK(scan.blocks[0].verdict == FT_EDGEBAND_LEARNING);
  CHECK(scan.blocks[1].verdict == FT_EDGEBAND_LEARNING);
  CHECK(ft_join_edge_scan(&scan, &fresh, false) == 2);
  CHECK(fresh.count == 2 && fresh.strips == 0);
  CHECK_NEAR(fresh.mean_um, 100.0, 1e-3);
  ft_free_edge_scan(&scan);
  free(a);
  free(b);
  /* bad arguments refused */
  CHECK(ft_begin_edge_scan(&scan, 4, 2540, 2.0, NULL, &e) == -1);
  CHECK(ft_begin_edge_scan(&scan, 64, 0, 2.0, NULL, &e) == -1);
  CHECK(ft_begin_edge_scan(&scan, 64, 2540, -1, NULL, &e) == -1);
}

int main(void) {
  test_rise();
  test_long_edges();
  test_band();
  test_scan();
  return TEST_DONE();
}
