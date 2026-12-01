/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_nr.h"
#include "ft_nr_backend.h"
#include "test/ftest.h"

static uint32_t rng = 5;
static double urand(void) {
  rng = rng * 1664525u + 1013904223u;
  return ((rng >> 8) + 0.5) / 16777216.0;
}
static double gauss(void) {
  return sqrt(-2 * log(urand())) * cos(6.283185307179586 * urand());
}
static double poisson_knuth_or_rounded_normal_from_30(double lam) {
  if(lam < 30) {
    double l = exp(-lam), p = 1;
    int k = -1;
    do {
      k++;
      p *= urand();
    } while(p > l);
    return k;
  } else {
    double v = floor(lam + sqrt(lam) * gauss() + 0.5);
    return v < 0 ? 0 : v;
  }
}

static const double SLOPE_OF_5000_ELECTRONS_AT_T1 = 2e-4, O = 1e-7;
#define S SLOPE_OF_5000_ELECTRONS_AT_T1
static double sample_poisson_gaussian(double t) {
  return S * poisson_knuth_or_rounded_normal_from_30(t / S) + sqrt(O) * gauss();
}

enum { NZ = 1 << 18, W = 256, H = 256 };
static float z[NZ], zi[NZ];
static float clean[W * H * 3], noisy[W * H * 3], out[W * H * 3];
static unsigned char scratch[5 * W * H * sizeof(float) + W * 4 + 4096 * 1024];
static double prof[6];

static double get_opponent(const float* p, int plane) {
  return plane == 0   ? (p[0] + p[1] + p[2]) / sqrt(3.0)
         : plane == 1 ? (p[0] - p[2]) / sqrt(2.0)
                      : (p[0] - 2 * p[1] + p[2]) / sqrt(6.0);
}

static double get_10_90_rise_px_of_row_averaged_green_at_the_middle(
  const float* im, double lo, double hi) {
  double profile[W], x10 = -1, x90 = -1;
  int x, y;
  for(x = 0; x < W; x++) {
    profile[x] = 0;
    for(y = 40; y < H - 40; y++) profile[x] += im[3 * (y * W + x) + 1];
    profile[x] /= H - 80;
  }
  for(x = W / 2 - 20; x < W / 2 + 20; x++) {
    double a = (profile[x] - lo) / (hi - lo),
           b = (profile[x + 1] - lo) / (hi - lo);
    if(x10 < 0 && a < 0.1 && b >= 0.1) x10 = x + (0.1 - a) / (b - a);
    if(x90 < 0 && a < 0.9 && b >= 0.9) x90 = x + (0.9 - a) / (b - a);
  }
  return x90 - x10;
}

static void test_transform_stabilises_poisson_gaussian_noise_to_sigma_1(void) {
  int i, lvl;
  for(lvl = 0; lvl < 8; lvl++) {
    double t = 0.001 * pow(1000, lvl / 7.0), m = 0, m2 = 0;
    for(i = 0; i < NZ; i++) z[i] = (float)sample_poisson_gaussian(t);
    ft_stabilise_variance(z, NZ, S, O, zi);
    for(i = 0; i < NZ; i++) {
      m += zi[i];
      m2 += (double)zi[i] * zi[i];
    }
    m /= NZ;
    CHECK_NEAR(sqrt(m2 / NZ - m * m), 1.0, 0.05);
  }
}

static void test_unbiased_inverse_returns_the_mean_where_algebra_misses(void) {
  int i, lvl;
  for(lvl = 0; lvl < 4; lvl++) {
    static const double tv[4] = {0.001, 0.01, 0.15, 0.6};
    double m = 0, sample_mean_t = 0;
    float mz, back;
    for(i = 0; i < NZ; i++) {
      z[i] = (float)sample_poisson_gaussian(tv[lvl]);
      sample_mean_t += z[i];
    }
    sample_mean_t /= NZ;
    ft_stabilise_variance(z, NZ, S, O, zi);
    for(i = 0; i < NZ; i++) m += zi[i];
    mz = (float)(m / NZ);
    ft_unstabilise_variance(&mz, 1, S, O, &back);
    CHECK_NEAR(back, sample_mean_t, 0.002 * sample_mean_t);
    if(lvl == 0) {
      double alg = (S * mz / 2) * (S * mz / 2) / S - 0.375 * S - O / S;
      CHECK(fabs(alg / sample_mean_t - 1) > 0.02);
    }
  }
}

static void test_sensor_nr_on_a_step_gains_6_db_and_keeps_the_edge(void) {
  int i, c, x, y;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++) {
      double t = x < W / 2 ? 0.03 + 0.04 * x / (W / 2) : 0.4;
      for(c = 0; c < 3; c++) {
        clean[3 * (y * W + x) + c] = (float)t;
        noisy[3 * (y * W + x) + c] = (float)sample_poisson_gaussian(t);
      }
    }
  memcpy(out, noisy, sizeof out);
  ft_reduce_sensor_noise(out, W, H, prof, 1, 2, scratch);
  double en = 0, ed = 0;
  for(i = 0; i < W * H * 3; i++) {
    en += (noisy[i] - clean[i]) * (double)(noisy[i] - clean[i]);
    ed += (out[i] - clean[i]) * (double)(out[i] - clean[i]);
  }
  CHECK(10 * log10(en / ed) >= 6);
  CHECK(
    get_10_90_rise_px_of_row_averaged_green_at_the_middle(out, 0.07, 0.4) -
      get_10_90_rise_px_of_row_averaged_green_at_the_middle(clean, 0.07, 0.4) <=
    1.0);
}

static void test_sensor_nr_reduces_chroma_harder_than_luma(void) {
  double rn[3] = {0, 0, 0}, rd[3] = {0, 0, 0};
  int c, x, y;
  for(y = 8; y < H - 8; y++)
    for(x = W / 2 + 8; x < W - 8; x++)
      for(c = 0; c < 3; c++) {
        size_t at = 3 * (size_t)(y * W + x);
        double a = get_opponent(noisy + at, c) - get_opponent(clean + at, c);
        double b = get_opponent(out + at, c) - get_opponent(clean + at, c);
        rn[c] += a * a;
        rd[c] += b * b;
      }
  CHECK((rd[1] + rd[2]) / (rn[1] + rn[2]) < 0.8 * rd[0] / rn[0]);
}

static void test_sensor_nr_at_threshold_0_is_bit_identical(void) {
  memcpy(out, noisy, sizeof out);
  ft_reduce_sensor_noise(out, W, H, prof, 0, 0, scratch);
  CHECK(memcmp(out, noisy, sizeof out) == 0);
}

static void test_dense_flat_patch_keeps_its_mean_within_0_2_percent(void) {
  double mn = 0, mo = 0;
  int i;
  for(i = 0; i < W * H * 3; i++)
    noisy[i] = (float)sample_poisson_gaussian(0.002);
  memcpy(out, noisy, sizeof out);
  ft_reduce_sensor_noise(out, W, H, prof, 1, 2, scratch);
  for(i = 0; i < W * H * 3; i++) {
    mn += noisy[i];
    mo += out[i];
  }
  CHECK_NEAR(mo / mn, 1.0, 0.002);
}

static void test_estimated_profile_of_gaussian_noise_over_a_step(void) {
  int c, x, y;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++)
      for(c = 0; c < 3; c++)
        noisy[3 * (y * W + x) + c] =
          (float)((x < W / 2 ? 0.2 : 0.6) + 0.01 * gauss());
  ft_estimate_noise_profile(noisy, W, H, prof, scratch);
  for(c = 0; c < 3; c++) {
    CHECK(prof[2 * c] == 0);
    CHECK_NEAR(prof[2 * c + 1], 1e-4, 1e-5);
  }
}

static void test_grain_sigma_threshold_0_and_smoothing_over_a_film_base(void) {
  const double base[3] = {0.4, 0.7, 1.0}, sg = 0.02;
  double before = 0, after = 0;
  int c, x, y;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++)
      for(c = 0; c < 3; c++) {
        double d = 0.5 + 0.3 * x / W + (x > W / 2 ? 0.8 : 0) + sg * gauss();
        noisy[3 * (y * W + x) + c] = (float)pow(10, -(d + base[c]));
      }
  CHECK_NEAR(ft_measure_grain_sigma(noisy, W, H, scratch), sg, 0.1 * sg);
  memcpy(out, noisy, sizeof out);
  ft_reduce_grain(out, W, H, 0, scratch);
  CHECK(memcmp(out, noisy, sizeof out) == 0);
  memcpy(out, noisy, sizeof out);
  ft_reduce_grain(out, W, H, 2, scratch);
  for(y = 20; y < 100; y++)
    for(x = 20; x < 100; x++) {
      size_t at = 3 * (size_t)(y * W + x) + 1;
      double a = log10(noisy[at]) - log10(noisy[at + 3]);
      double b = log10(out[at]) - log10(out[at + 3]);
      before += a * a;
      after += b * b;
    }
  CHECK(after < 0.5 * before);
}

static void test_stabilise_with_slope_0_divides_by_sqrt_offset(void) {
  float value = 0.5f, stabilised, back;
  ft_stabilise_variance(&value, 1, 0, 0.04, &stabilised);
  CHECK_NEAR(stabilised, 0.5 / 0.2, 1e-6);
  ft_unstabilise_variance(&stabilised, 1, 0, 0.04, &back);
  CHECK_NEAR(back, 0.5, 1e-6);
}

static void test_unstabilise_at_or_below_2_sqrt_3_8_returns_0(void) {
  float z_low = (float)(2 * sqrt(0.375)), back = -1;
  ft_unstabilise_variance(&z_low, 1, S, O, &back);
  CHECK(back == 0);
}

int main(void) {
  int c;
  for(c = 0; c < 3; c++) {
    prof[2 * c] = S;
    prof[2 * c + 1] = O;
  }
  test_transform_stabilises_poisson_gaussian_noise_to_sigma_1();
  test_unbiased_inverse_returns_the_mean_where_algebra_misses();
  test_sensor_nr_on_a_step_gains_6_db_and_keeps_the_edge();
  test_sensor_nr_reduces_chroma_harder_than_luma();
  test_sensor_nr_at_threshold_0_is_bit_identical();
  test_dense_flat_patch_keeps_its_mean_within_0_2_percent();
  test_estimated_profile_of_gaussian_noise_over_a_step();
  test_grain_sigma_threshold_0_and_smoothing_over_a_film_base();
  test_stabilise_with_slope_0_divides_by_sqrt_offset();
  test_unstabilise_at_or_below_2_sqrt_3_8_returns_0();
  return TEST_DONE();
}
