/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_output_private.h"
#include "test/ftest.h"

#define PI 3.14159265358979323846
#define PUBLISHED_MATRIX_WHITE_Z_TOLERANCE 5e-4
#define TABLE_SHARE_OF_TRUE_BOUNDARY_MIN 0.92
#define TABLE_SHARE_OF_TRUE_BOUNDARY_MAX 1.08
#define UNDER_THE_KNEE_BY_MORE_THAN_THE_TABLE_ERROR 0.90
#define MONOTONE_SLACK 2e-4
#define TWO_DEGREES (2 * PI / 180)

static ft_output* out_s;
static ft_output* out_p3;
static ft_output* out_a;
static ft_output* out_clip;
static ft_err e;

static double frand(void) { return rand() / (RAND_MAX + 1.0); }

static void lch_of(const ft_output* o, const float rgb[3], double lch[3]) {
  double xyz[3], lab[3];
  int i;
  for(i = 0; i < 3; i++)
    xyz[i] = o->target_linear_to_xyz[3 * i] * rgb[0] +
             o->target_linear_to_xyz[3 * i + 1] * rgb[1] +
             o->target_linear_to_xyz[3 * i + 2] * rgb[2];
  ft_convert_xyz_to_oklab(xyz, lab);
  lch[0] = lab[0];
  lch[1] = sqrt(lab[1] * lab[1] + lab[2] * lab[2]);
  lch[2] = atan2(lab[2], lab[1]);
}

static void get_linear_rec2020_from_oklch(double L, double C, double h,
                                          float rgb[3]) {
  double lab[3], xyz[3], xy[8], m[9], inv[9];
  int i;
  lab[0] = L;
  lab[1] = C * cos(h);
  lab[2] = C * sin(h);
  ft_convert_oklab_to_xyz(lab, xyz);
  ft_get_space_primaries(FT_SPACE_REC2020, xy);
  ft_compute_rgb_to_xyz(xy, m);
  ft_invert_matrix3(m, inv);
  for(i = 0; i < 3; i++)
    rgb[i] = (float)(inv[3 * i] * xyz[0] +
                     inv[3 * i + 1] * xyz[1] +
                     inv[3 * i + 2] * xyz[2]);
}

static double find_target_max_chroma_independently(const ft_output* o, double L,
                                                   double h) {
  double lo = 0, hi = 0.6;
  int i, k;
  for(i = 0; i < 50; i++) {
    double c = 0.5 * (lo + hi), lab[3], xyz[3], v[3];
    int in = 1;
    lab[0] = L;
    lab[1] = c * cos(h);
    lab[2] = c * sin(h);
    ft_convert_oklab_to_xyz(lab, xyz);
    for(k = 0; k < 3; k++) {
      v[k] = o->xyz_to_target_linear[3 * k] * xyz[0] +
             o->xyz_to_target_linear[3 * k + 1] * xyz[1] +
             o->xyz_to_target_linear[3 * k + 2] * xyz[2];
      in &= v[k] >= 0 && v[k] <= 1;
    }
    if(in)
      lo = c;
    else
      hi = c;
  }
  return lo;
}

static double find_rec2020_max_chroma_in_steps(double L, double h) {
  double max_chroma = 0;
  for(int ci = 1; ci <= 400; ci++) {
    float r[3];
    get_linear_rec2020_from_oklch(L, ci * 0.001, h, r);
    if(r[0] < 0 || r[0] > 1 || r[1] < 0 || r[1] > 1 || r[2] < 0 || r[2] > 1)
      break;
    max_chroma = ci * 0.001;
  }
  return max_chroma;
}

static void to_target(const ft_output* o, const float in[3], float v[3]) {
  const float* m = o->linear_rec2020_to_linear_target;
  v[0] = m[0] * in[0] + m[1] * in[1] + m[2] * in[2];
  v[1] = m[3] * in[0] + m[4] * in[1] + m[5] * in[2];
  v[2] = m[6] * in[0] + m[7] * in[1] + m[8] * in[2];
}

static double hue_diff(double a, double b) {
  double d = fabs(a - b);
  return d > PI ? 2 * PI - d : d;
}

static void test_space_names_and_unknown_is_question_mark(void) {
  CHECK(strcmp(ft_describe_space(FT_SPACE_ADOBE_RGB), "Adobe RGB (1998)") == 0);
  CHECK(strcmp(ft_describe_space((ft_space)9), "?") == 0);
}

static void test_unknown_space_has_srgb_primaries(void) {
  double unknown[8], srgb[8];
  ft_get_space_primaries((ft_space)9, unknown);
  ft_get_space_primaries(FT_SPACE_SRGB, srgb);
  CHECK(memcmp(unknown, srgb, sizeof srgb) == 0);
}

static void test_matrices_match_published_with_white_y_1_at_d65(void) {
  static const double SRGB[9] = {0.4124564, 0.3575761, 0.1804375,
                                 0.2126729, 0.7151522, 0.0721750,
                                 0.0193339, 0.1191920, 0.9503041};
  static const double P3[9] = {0.4865709, 0.2656677, 0.1982173,
                               0.2289746, 0.6917385, 0.0792869,
                               0.0000000, 0.0451134, 1.0439444};
  static const double ADOBE[9] = {0.5767309, 0.1855540, 0.1881852,
                                  0.2973769, 0.6273491, 0.0752741,
                                  0.0270343, 0.0706872, 0.9911085};
  static const double R2020[9] = {0.6369580, 0.1446169, 0.1688810,
                                  0.2627002, 0.6779981, 0.0593017,
                                  0.0000000, 0.0280727, 1.0609851};
  const double* want[4] = {SRGB, P3, ADOBE, R2020};
  double xy[8], m[9], inv[9];
  for(int k = 0; k < 4; k++) {
    ft_get_space_primaries((ft_space)k, xy);
    ft_compute_rgb_to_xyz(xy, m);
    for(int i = 0; i < 9; i++) {
      CHECK_NEAR(m[i], want[k][i], PUBLISHED_MATRIX_WHITE_Z_TOLERANCE);
    }
    CHECK_NEAR(m[3] + m[4] + m[5], 1.0, 1e-12);
    CHECK_NEAR(
      (m[0] + m[1] + m[2]) / (m[0] + m[1] + m[2] + 1 + m[6] + m[7] + m[8]),
      0.3127, 1e-9);
  }
  CHECK(ft_invert_matrix3(m, inv) == 0);
}

static void test_singular_matrix_does_not_invert(void) {
  double singular[9] = {1, 2, 3, 2, 4, 6, 0, 1, 1}, inv[9];
  CHECK(ft_invert_matrix3(singular, inv) == -1);
}

static void test_compile_takes_known_spaces_and_gamuts_only(void) {
  static const double BT2087_INVERSE_REC2020_TO_SRGB[9] = {
    1.6604910021,  -0.5876411388, -0.0728498633, -0.1245504745, 1.1328998971,
    -0.0083494226, -0.0181507634, -0.1005788980, 1.1187296614};
  CHECK(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, out_s, &e) == 0);
  for(int i = 0; i < 9; i++) {
    CHECK_NEAR(out_s->linear_rec2020_to_linear_target[i],
               BT2087_INVERSE_REC2020_TO_SRGB[i], 2e-6);
  }
  CHECK(ft_compile_output(FT_SPACE_DISPLAY_P3, FT_GAMUT_SOFT, out_p3, &e) == 0);
  CHECK(ft_compile_output(FT_SPACE_ADOBE_RGB, FT_GAMUT_SOFT, out_a, &e) == 0);
  CHECK(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_CLIP, out_clip, &e) == 0);
  CHECK(ft_compile_output((ft_space)9, FT_GAMUT_SOFT, out_clip, &e) == -1);
  CHECK(ft_compile_output(FT_SPACE_SRGB, (ft_gamut)5, out_clip, &e) == -1);
  CHECK(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_CLIP, out_clip, &e) == 0);
}

static void test_oklab_matches_ottossons_published_pairs(void) {
  static const double X[4][3] = {
    {0.950, 1.000, 1.089}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  static const double L[4][3] = {{1.000, 0.000, 0.000},
                                 {0.450, 1.236, -0.019},
                                 {0.922, -0.671, 0.263},
                                 {0.153, -1.415, -0.449}};
  for(int k = 0; k < 4; k++) {
    double lab[3], back[3];
    ft_convert_xyz_to_oklab(X[k], lab);
    for(int i = 0; i < 3; i++) CHECK_NEAR(lab[i], L[k][i], 1.5e-3);
    ft_convert_oklab_to_xyz(lab, back);
    for(int i = 0; i < 3; i++) CHECK_NEAR(back[i], X[k][i], 1e-9);
  }
}

static void test_d65_white_from_its_xy_is_oklab_grey(void) {
  double white[3] = {0.3127 / 0.3290, 1, (1 - 0.3127 - 0.3290) / 0.3290};
  double lab[3];
  ft_convert_xyz_to_oklab(white, lab);
  CHECK(fabs(lab[1]) < 1e-6 && fabs(lab[2]) < 1e-6);
  CHECK(sqrt(lab[1] * lab[1] + lab[2] * lab[2]) <= FT_OUTPUT_GREY_MAX_CHROMA);
}

static void test_transfer_curves_and_their_inverses(void) {
  CHECK_NEAR(ft_encode_space(FT_SPACE_SRGB, 0.5), 0.735356983, 1e-8);
  CHECK_NEAR(ft_encode_space(FT_SPACE_SRGB, 0.002), 0.02584, 1e-9);
  CHECK_NEAR(ft_encode_space(FT_SPACE_DISPLAY_P3, 0.5), 0.735356983, 1e-8);
  CHECK_NEAR(ft_encode_space(FT_SPACE_ADOBE_RGB, 0.5), pow(0.5, 256.0 / 563.0),
             1e-12);
  CHECK_NEAR(ft_encode_space(FT_SPACE_REC2020, 0.01), 0.045, 1e-12);
  CHECK(ft_encode_space(FT_SPACE_SRGB, -1) == 0);
  CHECK(ft_encode_space(FT_SPACE_SRGB, 2) == 1);
  for(int k = 0; k < 4; k++)
    for(int i = 0; i <= 1000; i++) {
      double v = i / 1000.0;
      CHECK_NEAR(ft_decode_space((ft_space)k, ft_encode_space((ft_space)k, v)),
                 v, 1e-9);
    }
}

static void test_encode_of_1_is_exactly_1_in_every_space(void) {
  CHECK(ft_encode_space(FT_SPACE_SRGB, 1) == 1);
  CHECK(ft_encode_space(FT_SPACE_DISPLAY_P3, 1) == 1);
  CHECK(ft_encode_space(FT_SPACE_ADOBE_RGB, 1) == 1);
  CHECK(ft_encode_space(FT_SPACE_REC2020, 1) == 1);
}

static void test_decode_clamps_to_0_and_1(void) {
  for(int k = 0; k < 4; k++) {
    CHECK(ft_decode_space((ft_space)k, -1) == 0);
    CHECK(ft_decode_space((ft_space)k, 2) == 1);
  }
}

static void test_curve_table_is_within_1_5_of_65535_of_the_exact_curve(void) {
  double worst = 0;
  srand(3);
  for(int i = 0; i < 100000; i++) {
    float grey_fits_every_space[3], o[3], v[3];
    double x = pow(frand(), 2.2);
    grey_fits_every_space[0] = grey_fits_every_space[1] =
      grey_fits_every_space[2] = (float)x;
    ft_apply_output(out_a, grey_fits_every_space, o, 1);
    to_target(out_a, grey_fits_every_space, v);
    for(int k = 0; k < 3; k++) {
      double d = fabs(o[k] - ft_encode_space(FT_SPACE_ADOBE_RGB, v[k]));
      if(d > worst) worst = d;
    }
    ft_apply_output(out_s, grey_fits_every_space, o, 1);
    to_target(out_s, grey_fits_every_space, v);
    for(int k = 0; k < 3; k++) {
      double d = fabs(o[k] - ft_encode_space(FT_SPACE_SRGB, v[k]));
      if(d > worst) worst = d;
    }
  }
  CHECK(worst <= 1.5 / 65535);
}

static void test_mid_grey_encodes_to_0_4614_nan_and_inf_black_in_place(void) {
  float px[9] = {0.18f, 0.18f, 0.18f, NAN, 0.5f, 0.5f, 0.5f, INFINITY, 0.5f};
  ft_apply_output(out_s, px, px, 3);
  CHECK_NEAR(px[0], 0.46135612, 2.0 / 65535);
  CHECK(fabs(px[0] - px[1]) < 1e-6 && fabs(px[1] - px[2]) < 1e-6);
  for(int i = 3; i < 9; i++) CHECK(px[i] == 0);
}

static double look_up_table_bilinear(
  const float table[FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS + 1]
                   [FT_OUTPUT_BOUNDARY_HUE_STEPS + 1],
  int row, int column) {
  return 0.25 * (table[row][column] +
                 table[row][column + 1] +
                 table[row + 1][column] +
                 table[row + 1][column + 1]);
}

static void test_boundary_table_is_within_8_percent_of_the_true_boundary(void) {
  const ft_output* outs[3] = {out_s, out_p3, out_a};
  for(int k = 0; k < 3; k++) {
    for(int row = 6; row < FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS - 6; row += 5) {
      for(int column = 0; column < FT_OUTPUT_BOUNDARY_HUE_STEPS; column += 3) {
        double L = (row + 0.5) / FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS;
        double h = 2 * PI * (column + 0.5) / FT_OUTPUT_BOUNDARY_HUE_STEPS;
        double table =
          look_up_table_bilinear(outs[k]->target_max_chroma, row, column);
        double truth = find_target_max_chroma_independently(outs[k], L, h);
        CHECK(table >= TABLE_SHARE_OF_TRUE_BOUNDARY_MIN * truth &&
              table <= TABLE_SHARE_OF_TRUE_BOUNDARY_MAX * truth);
      }
    }
  }
}

static void test_soft_gamut_leaves_greys_and_colours_below_knee_identical(
  void) {
  int identical_checks_run = 0;
  srand(7);
  for(int i = 0; i < 20000; i++) {
    float rgb[3], before[3];
    double lch[3];
    rgb[0] = (float)frand();
    rgb[1] = (float)frand();
    rgb[2] = (float)frand();
    bool is_grey = i % 10 == 0;
    if(is_grey) rgb[1] = rgb[2] = rgb[0];
    lch_of(out_s, rgb, lch);
    memcpy(before, rgb, sizeof rgb);
    ft_map_output_gamut(out_s, rgb);
    if(is_grey ||
       lch[1] < UNDER_THE_KNEE_BY_MORE_THAN_THE_TABLE_ERROR *
                  FT_OUTPUT_KNEE_SHARE_OF_BOUNDARY *
                  find_target_max_chroma_independently(out_s, lch[0], lch[2])) {
      CHECK(memcmp(before, rgb, sizeof rgb) == 0);
      identical_checks_run++;
    }
  }
  CHECK(identical_checks_run > 5000);
}

static void test_rec2020_maps_in_keeping_hue_lightness_monotone_chroma(void) {
  const ft_output* outs[3] = {out_s, out_p3, out_a};
  double worst_h = 0, worst_l = 0;
  int pull_in_checks_run = 0;
  for(int k = 0; k < 3; k++) {
    for(int li = 1; li < 20; li++)
      for(int hi = 0; hi < 72; hi++) {
        double L = li / 20.0, h = 2 * PI * hi / 72, prev = -1;
        double prev_in = -1;
        double cmax2020 = find_rec2020_max_chroma_in_steps(L, h);
        double bc = find_target_max_chroma_independently(outs[k], L, h);
        bool is_rec2020_wider = cmax2020 > 1.02 * bc;
        for(int ci = 0; ci <= 100; ci++) {
          double C = cmax2020 * ci / 100, lch[3], lin[3];
          float r[3], v[3];
          get_linear_rec2020_from_oklch(L, C, h, r);
          to_target(outs[k], r, v);
          lch_of(outs[k], v, lin);
          ft_map_output_gamut(outs[k], v);
          lch_of(outs[k], v, lch);
          bool is_rec2020_edge = ci == 100;
          if(is_rec2020_edge && is_rec2020_wider) {
            bool lands_near_the_target_edge = lch[1] >= 0.9 * bc;
            CHECK(lands_near_the_target_edge);
          }
          bool is_above_knee = lin[1] > FT_OUTPUT_KNEE_SHARE_OF_BOUNDARY * bc;
          if(prev >= 0 && is_above_knee) {
            bool slope_is_at_most_1 = lch[1] - prev <= lin[1] - prev_in + 1e-4;
            CHECK(slope_is_at_most_1);
          }
          if(is_rec2020_wider && lin[1] > 0.85 * bc && lin[1] < 0.98 * bc) {
            bool is_pulled_in = lch[1] < lin[1];
            CHECK(is_pulled_in);
            pull_in_checks_run++;
          }
          prev_in = lin[1];
          CHECK(lch[1] >= prev - MONOTONE_SLACK);
          CHECK(prev < 0 || lch[1] - prev < 0.02);
          if(C > 0.02 && lch[1] > 0.02 && hue_diff(lch[2], h) > worst_h)
            worst_h = hue_diff(lch[2], h);
          if(fabs(lch[0] - L) > worst_l) worst_l = fabs(lch[0] - L);
          prev = lch[1];
        }
      }
  }
  CHECK(pull_in_checks_run > 100);
  CHECK(worst_h < TWO_DEGREES);
  CHECK(worst_l < 0.01);
}

static void test_huge_input_stays_in_range_and_nan_is_black(void) {
  static const float BAD[3][3] = {
    {3e38f, 0, 0}, {-3e38f, 3e38f, 0}, {1e30f, 1e30f, 1e30f}};
  const ft_output* all[4] = {out_s, out_p3, out_a, out_clip};
  ft_output* rec = ft_new_output();
  float nan3[3] = {NAN, 0.5f, 0.5f};
  CHECK(rec != NULL);
  CHECK(ft_compile_output(FT_SPACE_REC2020, FT_GAMUT_SOFT, rec, &e) == 0);
  for(int k = 0; k < 5; k++)
    for(int j = 0; j < 3; j++) {
      float o[3];
      ft_apply_output(k < 4 ? all[k] : rec, BAD[j], o, 1);
      for(int c = 0; c < 3; c++) CHECK(o[c] >= 0 && o[c] <= 1);
    }
  ft_free_output(rec);
  ft_map_output_gamut(out_s, nan3);
  CHECK(nan3[0] == 0 && nan3[1] == 0 && nan3[2] == 0);
}

static void test_clip_is_a_plain_per_channel_clamp(void) {
  float v[3] = {-0.2f, 0.5f, 1.3f};
  ft_map_output_gamut(out_clip, v);
  CHECK(v[0] == 0 && v[1] == 0.5f && v[2] == 1);
}

static void test_8_bit_dither_is_deterministic_unbiased_tiled_exact_ends(void) {
  enum { N = 60000 };
  static float flat[N * 3];
  static unsigned char q[N * 3], q2[N * 3];
  double sum = 0;
  for(int i = 0; i < N * 3; i++) flat[i] = 0.5004f;
  ft_quantise_output8(flat, q, N, 0);
  ft_quantise_output8(flat, q2, N, 0);
  CHECK(memcmp(q, q2, sizeof q) == 0);
  for(int i = 0; i < N * 3; i++) {
    CHECK(q[i] >= 127 && q[i] <= 129);
    sum += q[i];
  }
  CHECK_NEAR(sum / (N * 3) / 255, 0.5004, 0.01 / 255);
  ft_quantise_output8(flat, q2, N / 2, 0);
  ft_quantise_output8(flat + N / 2 * 3, q2 + N / 2 * 3, N / 2, N / 2);
  CHECK(memcmp(q, q2, sizeof q) == 0);
  flat[0] = 0;
  flat[1] = 1;
  flat[2] = -3;
  flat[3] = NAN;
  ft_quantise_output8(flat, q, 2, 77);
  CHECK(q[0] == 0 && q[1] == 255 && q[2] == 0 && q[3] == 0);
}

static void test_output_tables_are_srgb_soft(void) {
  ft_output_tables t;
  ft_borrow_output_tables(out_s, &t);
  CHECK(t.is_soft_gamut == 1 && t.is_clip_only == 0);
  CHECK(t.linear_rec2020_to_linear_target ==
        out_s->linear_rec2020_to_linear_target);
  CHECK(t.target_linear_to_xyz == out_s->target_linear_to_xyz);
  CHECK(t.xyz_to_target_linear == out_s->xyz_to_target_linear);
  CHECK(t.target_max_chroma == &out_s->target_max_chroma[0][0]);
  CHECK(t.rec2020_max_chroma == &out_s->rec2020_max_chroma[0][0]);
  CHECK(t.curve_by_sqrt_value == out_s->curve_by_sqrt_value);
  CHECK(t.curve_by_sqrt_value[0] == (float)ft_encode_space(FT_SPACE_SRGB, 0));
  ft_borrow_output_tables(out_clip, &t);
  CHECK(t.is_soft_gamut == 0 && t.is_clip_only == 1);
  ft_output* rec = ft_new_output();
  CHECK(ft_compile_output(FT_SPACE_REC2020, FT_GAMUT_SOFT, rec, &e) == 0);
  ft_borrow_output_tables(rec, &t);
  CHECK(t.is_soft_gamut == 1 && t.is_clip_only == 1);
  ft_free_output(rec);
}

int main(void) {
  out_s = ft_new_output();
  CHECK(out_s != NULL);
  out_p3 = ft_new_output();
  CHECK(out_p3 != NULL);
  out_a = ft_new_output();
  CHECK(out_a != NULL);
  out_clip = ft_new_output();
  CHECK(out_clip != NULL);
  test_space_names_and_unknown_is_question_mark();
  test_unknown_space_has_srgb_primaries();
  test_matrices_match_published_with_white_y_1_at_d65();
  test_singular_matrix_does_not_invert();
  test_compile_takes_known_spaces_and_gamuts_only();
  test_oklab_matches_ottossons_published_pairs();
  test_d65_white_from_its_xy_is_oklab_grey();
  test_transfer_curves_and_their_inverses();
  test_encode_of_1_is_exactly_1_in_every_space();
  test_decode_clamps_to_0_and_1();
  test_curve_table_is_within_1_5_of_65535_of_the_exact_curve();
  test_mid_grey_encodes_to_0_4614_nan_and_inf_black_in_place();
  test_boundary_table_is_within_8_percent_of_the_true_boundary();
  test_soft_gamut_leaves_greys_and_colours_below_knee_identical();
  test_rec2020_maps_in_keeping_hue_lightness_monotone_chroma();
  test_huge_input_stays_in_range_and_nan_is_black();
  test_clip_is_a_plain_per_channel_clamp();
  test_8_bit_dither_is_deterministic_unbiased_tiled_exact_ends();
  test_output_tables_are_srgb_soft();
  ft_free_output(out_s);
  ft_free_output(out_p3);
  ft_free_output(out_a);
  ft_free_output(out_clip);
  return TEST_DONE();
}
