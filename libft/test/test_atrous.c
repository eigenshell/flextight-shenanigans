/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_atrous.h"
#include "test/ftest.h"

static uint32_t rng = 1234;
static double urand(void) {
  rng = rng * 1664525u + 1013904223u;
  return ((rng >> 8) + 0.5) / 16777216.0;
}
static double gauss(void) {
  return sqrt(-2 * log(urand())) * cos(6.283185307179586 * urand());
}

enum { N = 1024, W = 300, H = 400 };
static float big[N * N], c0[N * N], c1[N * N], row[N];
static float in[W * H], out[W * H], band[W * H];
static unsigned char scratch[(2 * N * N + N) * sizeof(float)];

static void test_noise_std_factors_match_unit_white_noise_within_2_percent(
  void) {
  float *a = c0, *b = c1, *t;
  int i, j;
  for(i = 0; i < N * N; i++) big[i] = (float)gauss();
  memcpy(a, big, sizeof big);
  for(j = 0; j < FT_ATROUS_SCALES; j++) {
    double m = 0, m2 = 0;
    ft_smooth_atrous(a, N, N, j, b, row);
    for(i = 0; i < N * N; i++) {
      double d = (double)a[i] - b[i];
      m += d;
      m2 += d * d;
    }
    m /= N * N;
    CHECK_NEAR(sqrt(m2 / (N * N) - m * m), FT_ATROUS_NOISE_STD[j],
               0.02 * FT_ATROUS_NOISE_STD[j]);
    t = a;
    a = b;
    b = t;
  }
}

static void test_threshold_0_reconstructs_the_plane(void) {
  int i;
  for(i = 0; i < W * H; i++) in[i] = (float)urand();
  ft_shrink_atrous(in, W, H, out, 0, 1, scratch);
  for(i = 0; i < W * H; i++) CHECK(fabs(out[i] - in[i]) <= 1e-6);
}

static void test_threshold_3_removes_most_unit_white_noise(void) {
  double so = 0;
  int i;
  for(i = 0; i < W * H; i++) in[i] = (float)gauss();
  ft_shrink_atrous(in, W, H, out, 3, 1, scratch);
  for(i = 0; i < W * H; i++) so += (double)out[i] * out[i];
  CHECK(sqrt(so / (W * H)) < 0.25);
}

static void test_gradient_away_from_the_edges_survives_any_threshold(void) {
  const int edge = 64;
  int i;
  for(i = 0; i < W * H; i++)
    in[i] = (float)(0.001 * (i % W) + 0.0005 * (i / W));
  ft_shrink_atrous(in, W, H, out, 3, 0.01, scratch);
  for(i = 0; i < W * H; i++)
    if(i % W >= edge && i % W < W - edge && i / W >= edge && i / W < H - edge)
      CHECK(fabs(out[i] - in[i]) <= 1e-5);
}

static void test_in_place_shrink_equals_one_into_another_plane(void) {
  int i;
  for(i = 0; i < W * H; i++) in[i] = (float)(urand() + (i % W > W / 2));
  ft_shrink_atrous(in, W, H, out, 1.7, 0.2, scratch);
  memcpy(band, in, sizeof in);
  ft_shrink_atrous(band, W, H, band, 1.7, 0.2, scratch);
  CHECK(memcmp(out, band, sizeof out) == 0);
}

static void test_plane_below_min_side_passes_with_nan_and_inf_as_0(void) {
  int i;
  for(i = 0; i < 20 * 20; i++) in[i] = (float)urand();
  in[0] = NAN;
  in[1] = INFINITY;
  ft_shrink_atrous(in, 20, 20, out, 2, 1, scratch);
  CHECK(out[0] == 0 && out[1] == 0);
  for(i = 2; i < 20 * 20; i++) CHECK(out[i] == in[i]);
}

static void test_min_side_lets_one_mirror_cover_the_widest_hole(void) {
  int widest_tap_offset = 2 * (1 << (FT_ATROUS_SCALES - 1));
  CHECK(FT_ATROUS_MIN_SIDE - 1 >= widest_tap_offset);
}

int main(void) {
  test_noise_std_factors_match_unit_white_noise_within_2_percent();
  test_threshold_0_reconstructs_the_plane();
  test_threshold_3_removes_most_unit_white_noise();
  test_gradient_away_from_the_edges_survives_any_threshold();
  test_in_place_shrink_equals_one_into_another_plane();
  test_plane_below_min_side_passes_with_nan_and_inf_as_0();
  test_min_side_lets_one_mirror_cover_the_widest_hole();
  return TEST_DONE();
}
