/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_noise_model.h"
#include "test/ftest.h"

static uint32_t rng = 77;
static double urand(void) {
  rng = rng * 1664525u + 1013904223u;
  return ((rng >> 8) + 0.5) / 16777216.0;
}
static double gauss(void) {
  return sqrt(-2 * log(urand())) * cos(6.283185307179586 * urand());
}

enum { PX = 256, ND = 200, NW = 50, NL = 64 };
static const double READ_SIGMA_DN = 3.0, GAIN_VARIANCE_DN_PER_DN = 1.5;
static const double ROUNDING_VARIANCE_DN2 = 1 / 12.0;
static double dark[PX * 3], span[PX * 3];
static unsigned short cal[(ND + NW) * PX * 3], raw[NL * PX * 3];
static float dref[PX * 3], wref[PX * 3], t[NL * PX * 3];
static double prof[6];

static unsigned short dn(double mean, double sig) {
  double v = floor(mean + sig * gauss() + 0.5);
  return (unsigned short)(v < 0 ? 0 : v > 65535 ? 65535 : v);
}

static void make_cal_with_read_and_shot_noise(int nd, int nw) {
  const double RD = READ_SIGMA_DN, G = GAIN_VARIANCE_DN_PER_DN;
  int l, i;
  for(l = 0; l < nd + nw; l++)
    for(i = 0; i < PX * 3; i++)
      cal[(size_t)l * PX * 3 + i] =
        l < nd ? dn(dark[i], RD)
               : dn(dark[i] + span[i], sqrt(G * span[i] + RD * RD));
}

static void check_profile_within_3_percent(int dark_lines_averaged) {
  const double RD = READ_SIGMA_DN, G = GAIN_VARIANCE_DN_PER_DN;
  int i, c;
  for(c = 0; c < 3; c++) {
    double isp = 0, isp2 = 0, s, o;
    for(i = c; i < PX * 3; i += 3) {
      isp += 1 / span[i];
      isp2 += 1 / (span[i] * span[i]);
    }
    isp /= PX;
    isp2 /= PX;
    s = G * isp;
    o = (RD * RD + ROUNDING_VARIANCE_DN2) *
        (1 + 1.0 / dark_lines_averaged) *
        isp2;
    CHECK_NEAR(prof[2 * c], s, 0.03 * s);
    CHECK_NEAR(prof[2 * c + 1], o, 0.03 * o);
  }
}

static void test_profile_is_within_3_percent_of_the_synthesis(void) {
  ft_err e;
  make_cal_with_read_and_shot_noise(ND, NW);
  CHECK(ft_measure_noise_profile(cal, ND + NW, PX, prof, &e) == 0);
  check_profile_within_3_percent(ND);
}

static void test_profile_predicts_developed_pixel_variance_within_5_percent(
  void) {
  const double RD = READ_SIGMA_DN, G = GAIN_VARIANCE_DN_PER_DN;
  ft_err e;
  int i, c, lvl;
  CHECK(ft_split_calibration(cal, ND + NW, PX, dref, wref, &e) == 0);
  for(lvl = 0; lvl < 4; lvl++) {
    static const double tv[4] = {0.01, 0.05, 0.3, 0.85};
    for(i = 0; i < NL * PX * 3; i++) {
      int p = i % (PX * 3);
      raw[i] =
        dn(dark[p] + tv[lvl] * span[p], sqrt(G * tv[lvl] * span[p] + RD * RD));
    }
    ft_apply_flat_field(raw, NL, PX, dref, wref, t);
    for(c = 0; c < 3; c++) {
      double m = 0, m2 = 0, n = 0, want;
      for(i = c; i < NL * PX * 3; i += 3) {
        m += t[i];
        m2 += (double)t[i] * t[i];
        n++;
      }
      m /= n;
      want = prof[2 * c] * tv[lvl] + prof[2 * c + 1];
      CHECK_NEAR(m2 / n - m * m, want, 0.05 * want);
    }
  }
}

static void test_lamp_transition_and_warm_up_are_not_pixel_noise(void) {
  const double RD = READ_SIGMA_DN;
  ft_err e;
  int i;
  make_cal_with_read_and_shot_noise(ND, NW);
  for(i = 0; i < PX * 3; i++) {
    int l;
    cal[(size_t)(ND - 1) * PX * 3 + i] =
      dn(dark[i] + (i / 3 < PX / 2 ? 0.08 : 0.02) * span[i], RD);
    for(l = ND; l < ND + NW; l++)
      cal[(size_t)l * PX * 3 + i] += (unsigned short)(l - ND) / 5;
  }
  CHECK(ft_measure_noise_profile(cal, ND + NW, PX, prof, &e) == 0);
  check_profile_within_3_percent(ND - 1);
}

static void test_too_few_dark_lines_give_no_profile(void) {
  ft_err e;
  make_cal_with_read_and_shot_noise(40, NW);
  CHECK(ft_measure_noise_profile(cal, 40 + NW, PX, prof, &e) == FT_NOISE_NONE);
  CHECK(strstr(e.message, "40 dark") != NULL);
}

static void test_noiseless_calibration_clamps_to_0_and_a_quarter_dn2(void) {
  ft_err e;
  int i, c, rc;
  for(i = 0; i < (ND + NW) * PX * 3; i++)
    cal[i] = (unsigned short)(i < ND * PX * 3 ? 300 : 6300);
  rc = ft_measure_noise_profile(cal, ND + NW, PX, prof, &e);
  CHECK(rc == FT_NOISE_CLAMPED && strstr(e.message, "clamped") != NULL);
  for(c = 0; c < 3; c++) {
    CHECK(prof[2 * c] == 0);
    CHECK_NEAR(prof[2 * c + 1], 0.25 / (6000.0 * 6000.0), 1e-15);
  }
}

static void test_pixel_without_white_dark_span_gives_no_profile(void) {
  ft_err e;
  int l;
  make_cal_with_read_and_shot_noise(ND, NW);
  for(l = ND; l < ND + NW; l++) cal[(size_t)l * PX * 3] = cal[0];
  CHECK(ft_measure_noise_profile(cal, ND + NW, PX, prof, &e) == FT_NOISE_NONE);
  CHECK(strstr(e.message, "no white-dark span") != NULL);
}

static void test_lines_of_a_flat_calibration_are_neither_dark_nor_white(void) {
  static uint8_t classes[ND + NW];
  static float scratch[ND + NW];
  int i;
  for(i = 0; i < (ND + NW) * PX * 3; i++) cal[i] = 300;
  ft_classify_calibration_lines(cal, ND + NW, PX, scratch, classes);
  for(i = 0; i < ND + NW; i++) CHECK(classes[i] == FT_CALIBRATION_NEITHER);
}

int main(void) {
  int i;
  for(i = 0; i < PX * 3; i++) {
    dark[i] = 290 + 20 * urand();
    span[i] = 5500 + 1000 * urand() + 300 * (i % 3);
  }
  test_profile_is_within_3_percent_of_the_synthesis();
  test_profile_predicts_developed_pixel_variance_within_5_percent();
  test_lamp_transition_and_warm_up_are_not_pixel_noise();
  test_too_few_dark_lines_give_no_profile();
  test_noiseless_calibration_clamps_to_0_and_a_quarter_dn2();
  test_pixel_without_white_dark_span_gives_no_profile();
  test_lines_of_a_flat_calibration_are_neither_dark_nor_white();
  return TEST_DONE();
}
