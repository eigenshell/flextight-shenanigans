/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_io.h"
#include "ft_focus_text.h"
#include "ft_sharpness.h"
#include "ft_stream_io.h"
#include "test/ftest.h"

static void test_bin_is_the_largest_whose_scale_stays_at_most_6300(void) {
  CHECK(ft_get_bin_for_ppi(525, FT_SCALE_MAX_PPI) == 12);
  CHECK(ft_get_bin_for_ppi(1000, FT_SCALE_MAX_PPI) == 6);
  CHECK(ft_get_bin_for_ppi(1075, FT_SCALE_MAX_PPI) == 4);
  CHECK(ft_get_bin_for_ppi(1200, FT_SCALE_MAX_PPI) == 4);
  CHECK(ft_get_bin_for_ppi(2000, FT_SCALE_MAX_PPI) == 3);
  CHECK(ft_get_bin_for_ppi(2400, FT_SCALE_MAX_PPI) == 2);
  CHECK(ft_get_bin_for_ppi(3150, FT_SCALE_MAX_PPI) == 2);
  CHECK(ft_get_bin_for_ppi(4000, FT_SCALE_MAX_PPI) == 1);
  CHECK(ft_get_bin_for_ppi(6300, FT_SCALE_MAX_PPI) == 1);
  CHECK(ft_get_bin_for_ppi(6301, FT_SCALE_MAX_PPI) == -1);
}

static void test_supported_ppi_is_525_to_6300(void) {
  CHECK(FT_CURVE_TRUSTED_MIN_SCALE_PPI == 1500.0);
  CHECK(ft_is_ppi_supported(525, FT_SCALE_MAX_PPI));
  CHECK(ft_is_ppi_supported(600, FT_SCALE_MAX_PPI));
  CHECK(ft_is_ppi_supported(634, FT_SCALE_MAX_PPI));
  CHECK(ft_is_ppi_supported(3150, FT_SCALE_MAX_PPI));
  CHECK(ft_is_ppi_supported(3500, FT_SCALE_MAX_PPI));
  CHECK(ft_is_ppi_supported(3800, FT_SCALE_MAX_PPI));
  CHECK(!ft_is_ppi_supported(500, FT_SCALE_MAX_PPI));
  CHECK(!ft_is_ppi_supported(6301, FT_SCALE_MAX_PPI));
}

static void test_optics_positions_match_the_2026_10_12_fit(void) {
  int64_t c, o;
  CHECK(ft_find_optics_positions(&ft_lens_default, 3807, &c, &o) == 0);
  CHECK(c == 440053 && o == 910852);
  CHECK(ft_find_optics_positions(&ft_lens_default, 6000, &c, &o) == 0);
  CHECK(c == 285187 && o == 998540);
  CHECK(ft_find_optics_positions(&ft_lens_default, 6300, &c, &o) == 0);
  CHECK(c == 259254 && o == 1005789);
}

static void test_low_scales_add_the_survey_correction_in_tandem(void) {
  int64_t c, o;
  CHECK(ft_find_optics_positions(&ft_lens_default, 1500, &c, &o) == 0);
  CHECK(c == 326230 - 4778 && o == 541866 - 4778);
  CHECK(ft_are_positions_safe(c, o));
  CHECK(ft_find_optics_positions(&ft_lens_default, 2000, &c, &o) == 0);
  CHECK(c == 423152 - 1358 && o == 694091 - 1358);
  CHECK(ft_are_positions_safe(c, o));
}

static void test_lens_correction_is_linear_and_held_flat_past_the_ends(void) {
  int64_t c, o;
  CHECK_NEAR(ft_get_lens_correction(&ft_lens_default, 1750), -3068, 1e-9);
  CHECK_NEAR(ft_get_lens_correction(&ft_lens_default, 2500), -679, 1e-9);
  CHECK(ft_get_lens_correction(&ft_lens_default, 3807) == 0);
  CHECK(ft_get_lens_correction(&ft_lens_default, 1000) == -11278);
  ft_lens bare = ft_lens_default;
  bare.correction_count = 0;
  CHECK(ft_get_lens_correction(&bare, 1500) == 0);
  CHECK(ft_find_optics_positions(&bare, 1500, &c, &o) == 0);
  CHECK(c == 326230 && o == 541866);
  CHECK(ft_find_optics_positions(&ft_lens_default, 1499, &c, &o) == -1);
}

static void test_safe_positions_hold_every_scan_and_stay_short_of_the_park(
  void) {
  int64_t c, o;
  CHECK(FT_SCAN_CCD_MIN_STEPS == 56674 && FT_SCAN_CCD_MAX_STEPS == 476000);
  CHECK(FT_SCAN_LENS_MIN_STEPS == 217000 && FT_SCAN_LENS_MAX_STEPS == 1018000);
  CHECK(FT_EXPLICIT_POSITIONS_MIN_SCALE_PPI == 980.0);
  CHECK(ft_are_positions_safe(317523, 530820));
  CHECK(ft_are_positions_safe(56674, 217000));
  CHECK(ft_are_positions_safe(466453, 833910));
  CHECK(!ft_are_positions_safe(56673, 217000));
  CHECK(!ft_are_positions_safe(56674, 216999));
  CHECK(ft_are_positions_safe(476000, 833910));
  CHECK(!ft_are_positions_safe(476001, 833910));
  CHECK(ft_are_positions_safe(259254, 1018000));
  CHECK(!ft_are_positions_safe(259254, 1018001));
  CHECK(ft_find_optics_positions(&ft_lens_default, 6400, &c, &o) == -1);
  CHECK(ft_are_positions_safe(285187, 998540));
  CHECK(ft_are_positions_safe(200000, 998540));
}

static void test_crossed_carriers_are_unsafe(void) {
  CHECK(!ft_are_positions_safe(1020000, 997296));
}

static void test_carrier_gap_must_be_at_least_150000_while_scanning(void) {
  CHECK(FT_PARK_GAP_STEPS == 1000 && FT_SCAN_GAP_MIN_STEPS == 150000);
  CHECK(ft_are_positions_safe(300000, 450000));
  CHECK(!ft_are_positions_safe(300001, 450000));
  CHECK(ft_are_positions_safe(476000, 626000));
  CHECK(!ft_are_positions_safe(476000, 625999));
  CHECK(ft_are_positions_safe(476000, 1018000));
  CHECK(!ft_are_positions_safe(1020000, 1021000));
}

static void test_tandem_focus_moves_ccd_and_lens_together(void) {
  int64_t c0, o0, c1, o1;
  CHECK(ft_find_optics_positions(&ft_lens_default, 6300, &c0, &o0) == 0);
  CHECK(ft_find_focused_optics_positions(&ft_lens_default, 6300, -2068, &c1,
                                         &o1) == 0);
  CHECK(c1 == c0 - 2068 && o1 == o0 - 2068);
  CHECK(ft_find_focused_optics_positions(&ft_lens_default, 100, 0, &c1, &o1) ==
        -1);
  CHECK(FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS == 4000);
  CHECK(FT_CALIBRATION_CCD_STEPS_COSTING_5_PERCENT == 1200 &&
        FT_CALIBRATION_CCD_BRACKET_MAX_STEPS == 12000);
}

static void test_sharpness_prefers_crisp_and_ignores_gain(void) {
  float crisp[128], soft[128], flat[128], ramp[128], dim[128];
  int i;
  for(i = 0; i < 128; i++) {
    crisp[i] = (i / 4) % 2 ? 0.8f : 0.2f;
    soft[i] = 0.5f + 0.15f * (float)sin(i * 3.14159 / 4);
    flat[i] = 0.5f;
    ramp[i] = 0.1f + 0.001f * (i % 16);
    dim[i] = crisp[i] * 0.01f;
  }
  CHECK(ft_measure_sharpness(crisp, 16, 8) > ft_measure_sharpness(soft, 16, 8));
  CHECK_NEAR(ft_measure_sharpness(flat, 16, 8), 0, 1e-12);
  CHECK_NEAR(ft_measure_sharpness(ramp, 16, 8), 0.001 / 0.1075, 0.0005);
  CHECK_NEAR(ft_measure_sharpness(dim, 16, 8),
             ft_measure_sharpness(crisp, 16, 8), 1e-5);
  CHECK(ft_measure_sharpness(crisp, 4, 32) == 0);
}

static void test_sharpness_beats_defocus_on_a_dense_noisy_slide(void) {
  enum { W = 96, H = 48 };
  static float crisp[W * H], soft[W * H], clean[W];
  unsigned st = 12345;
  int x, y, k;
  for(x = 0; x < W; x++) clean[x] = (x / 12) % 2 ? 0.014f : 0.006f;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++) {
      double u, v, n, box_sum = 0;
      for(k = -5; k <= 5; k++) box_sum += clean[(x + k + W) % W];
      st = st * 1103515245u + 12345u;
      u = (((st >> 8) & 0xffffff) + 0.5) / 16777216.0;
      st = st * 1103515245u + 12345u;
      v = ((st >> 8) & 0xffffff) / 16777216.0;
      n = 0.003 * sqrt(-2 * log(u)) * cos(2 * 3.14159265 * v);
      crisp[y * W + x] = (float)(clean[x] + n);
      soft[y * W + x] = (float)(box_sum / 11 + n);
    }
  CHECK(ft_measure_sharpness(crisp, W, H) >
        1.3 * ft_measure_sharpness(soft, W, H));
}

static void test_focus_file_reads_from_a_stream(void) {
  ft_lens a = ft_lens_default, b;
  ft_err e;
  FILE* f = tmpfile();
  CHECK(f != NULL);
  fputs(
    "# ft focus curve (thin lens, motor steps)\n"
    "film = 1468601.0\nw = 268105.0\nfl = 317836.0\np = 3.479900e-04\n"
    "correct = 1200 -11278\ncorrect = 1500 -4778\n"
    "correct = 2000 -1358\ncorrect = 3000 0\ncorrect = 6300 0\n",
    f);
  rewind(f);
  CHECK(ft_read_lens(&b, f, &e) == 0);
  CHECK_NEAR(b.film_steps, a.film_steps, 0.05);
  CHECK_NEAR(b.pixel_pitch_inches, a.pixel_pitch_inches, 1e-9);
  CHECK(b.correction_count == a.correction_count && b.correction_count == 5);
  CHECK(b.correction_scale_ppi[1] == 1500 &&
        b.correction_tandem_steps[1] == -4778);
  fclose(f);
}

static void test_focus_file_without_fl_and_p_is_refused(void) {
  ft_lens b;
  ft_err e;
  FILE* f = tmpfile();
  fputs("film = 1\nw = 2\n", f);
  rewind(f);
  CHECK(ft_read_lens(&b, f, &e) == -1);
  fclose(f);
}

static void test_optics_refuse_nan_scale_and_implausible_lens(void) {
  ft_lens bad = ft_lens_default;
  int64_t c2 = 7, o2 = 7;
  CHECK(ft_find_optics_positions(&ft_lens_default, NAN, &c2, &o2) == -1);
  bad.pixel_pitch_inches = 0;
  CHECK(ft_find_optics_positions(&bad, 5000, &c2, &o2) == -1);
  CHECK(c2 == 7 && o2 == 7);
}

static void test_default_curve_reproduces_the_eight_measured_peaks(void) {
  int64_t c, o;
  double M[8] = {3807, 4000, 4309, 4787, 5384, 5678, 5947, 6230};
  int64_t C[8] = {440254, 429917, 412759, 380637,
                  335765, 312131, 289987, 265226};
  int64_t L[8] = {911050, 922360, 938639, 959966,
                  981011, 989872, 997296, 1004246};
  int i;
  for(i = 0; i < 8; i++) {
    CHECK(ft_find_optics_positions(&ft_lens_default, M[i], &c, &o) == 0);
    CHECK(llabs(c - C[i]) < 700 && llabs(o - L[i]) < 350);
  }
}

static void test_focus_file_is_strict_and_leaves_the_lens_alone_on_failure(
  void) {
  ft_lens keep = {1, 2, 3, 4, 0, {0}, {0}, 0, 4000, ""}, l = keep;
  ft_err e;
  char big[400];
  static const char* bad[] = {
    "film = 1\nw = 2\nfl = 3\np = nan\n",
    "film = 1\nw = 2\nfl = 3\np = 1 junk\n",
    "film = 1\nw = 2\nfl = 3\np = 1\nbogus = 5\n",
    "film = 1\nw = 2\nfl = 3\np = 0\n",
    "film = 1\nw = 2\nfl = -3\np = 1\n",
  };
  int i;
  FILE* f;
  for(i = 0; i < 5; i++) {
    f = tmpfile();
    fputs(bad[i], f);
    rewind(f);
    CHECK(ft_read_lens(&l, f, &e) == -1);
    CHECK(l.film_steps == 1 &&
          l.image_distance_offset_steps == 2 &&
          l.focal_length_steps == 3 &&
          l.pixel_pitch_inches == 4);
    fclose(f);
  }
  memset(big, 'x', 200);
  big[200] = 0;
  f = tmpfile();
  fprintf(f, "# %s\n  # indented\nfilm = 1\nw = 2\nfl = 3\np = 4\n", big);
  rewind(f);
  CHECK(ft_read_lens(&l, f, &e) == 0);
  CHECK(l.film_steps == 1 &&
        l.image_distance_offset_steps == 2 &&
        l.focal_length_steps == 3 &&
        l.pixel_pitch_inches == 4);
  fclose(f);
}

static void test_focus_file_from_a_buffer_reads_only_its_length(void) {
  ft_lens keep = {1, 2, 3, 4, 0, {0}, {0}, 0, 4000, ""}, l = keep, s;
  ft_err e;
  static const char good_without_last_newline[] =
    "# fit\n  # x\nfilm = 1\nw = 2\nfl = 3\n"
    "p = 4";
  static const char* bad[] = {
    "film = 1\nw = 2\nfl = 3\np = nan\n",
    "film = 1\nw = 2\nfl = 3\np = 1 junk\n",
    "film = 1\nw = 2\nfl = 3\np = 1\nbogus = 5\n",
    "film = 1\nw = 2\nfl = 3\np = 0\n",
    "film = 1\nw = 2\n",
  };
  static const char* msg[] = {
    "focus file line 4: value not finite",
    "focus file line 4: expected key = number",
    "focus file line 5: unknown key bogus",
    "focus file: fl and p must be positive",
    "focus file: needs film, w, fl and p",
  };
  int i;
  FILE* f;
  CHECK(ft_parse_lens(&l, good_without_last_newline,
                      sizeof good_without_last_newline - 1, &e) == 0);
  CHECK(l.film_steps == 1 &&
        l.image_distance_offset_steps == 2 &&
        l.focal_length_steps == 3 &&
        l.pixel_pitch_inches == 4);
  l = keep;
  CHECK(ft_parse_lens(&l, good_without_last_newline,
                      sizeof good_without_last_newline - 2, &e) == -1);
  CHECK(strcmp(e.message, "focus file line 6: expected key = number") == 0);
  for(i = 0; i < 5; i++) {
    l = keep;
    CHECK(ft_parse_lens(&l, bad[i], strlen(bad[i]), &e) == -1);
    CHECK(strcmp(e.message, msg[i]) == 0);
    CHECK(l.film_steps == 1 &&
          l.image_distance_offset_steps == 2 &&
          l.focal_length_steps == 3 &&
          l.pixel_pitch_inches == 4);
    f = tmpfile();
    fputs(bad[i], f);
    rewind(f);
    CHECK(ft_read_lens(&s, f, &e) == -1);
    CHECK(strcmp(e.message, msg[i]) == 0);
    fclose(f);
  }
}

static void test_long_comment_is_fine_but_a_key_line_of_159_is_too_long(void) {
  ft_lens l, s;
  ft_err e;
  char line[200], text[400];
  FILE* f;
  int i;
  memset(line, 'x', 190);
  line[190] = 0;
  snprintf(text, sizeof text, "# %s\nfilm = 1\nw = 2\nfl = 3\np = 4\n", line);
  CHECK(ft_parse_lens(&l, text, strlen(text), &e) == 0);
  for(i = 158; i <= 159; i++) {
    int k = snprintf(text, sizeof text,
                     "film = 1%*s\nw = 2\nfl = 3\n"
                     "p = 4\n",
                     i - 8, "");
    int rp = ft_parse_lens(&l, text, (size_t)k, &e), rs;
    f = tmpfile();
    fputs(text, f);
    rewind(f);
    rs = ft_read_lens(&s, f, &e);
    fclose(f);
    CHECK(rp == rs);
    CHECK(rp == (i == 158 ? 0 : -1));
  }
  CHECK(strcmp(e.message, "focus file line 1: too long") == 0);
}

static void test_correction_scales_must_ascend(void) {
  ft_lens l;
  ft_err e;
  static const char text[] =
    "film = 1\nw = 2\nfl = 3\np = 4\n"
    "correct = 2000 -1\ncorrect = 1500 -2\n";
  CHECK(ft_parse_lens(&l, text, sizeof text - 1, &e) == -1);
  CHECK(strcmp(e.message, "focus file line 6: correction scales must ascend") ==
        0);
}

static void test_ccd_focal_length_moves_only_the_ccd(void) {
  static const char without_flc[] =
    "film = 1000000\nw = 10000\nfl = 100000\np = 0.0005\n";
  static const char with_flc[] =
    "film = 1000000\nw = 10000\nfl = 100000\nflc = 60000\np = 0.0005\n";
  ft_lens lens;
  ft_err e;
  int64_t c, o;
  CHECK(ft_parse_lens(&lens, without_flc, sizeof without_flc - 1, &e) == 0);
  CHECK(ft_find_optics_positions(&lens, 2000, &c, &o) == 0);
  CHECK(o == 800000 && c == 610000);
  CHECK(ft_parse_lens(&lens, with_flc, sizeof with_flc - 1, &e) == 0);
  CHECK(ft_find_optics_positions(&lens, 2000, &c, &o) == 0);
  CHECK(o == 800000 && c == 770000);
}

static void test_ccd_focal_length_must_be_positive(void) {
  static const char text[] =
    "film = 1000000\nw = 10000\nfl = 100000\nflc = -1\np = 0.0005\n";
  ft_lens lens = ft_lens_default;
  ft_err e;
  CHECK(ft_parse_lens(&lens, text, sizeof text - 1, &e) == -1);
  CHECK(strcmp(e.message, "focus file: flc must be positive") == 0);
  CHECK(lens.film_steps == ft_lens_default.film_steps);
}

static void test_focus_lines_take_any_spacing_and_refuse_odd_keys(void) {
  ft_lens l;
  ft_err e;
  static const char spaced[] =
    "film=1\nw  =\t2\nfl= 3 \np =4\r\ncorrect=2000 -1\n"
    "correct =\t3000\t-0.5e1 \n";
  CHECK(ft_parse_lens(&l, spaced, sizeof spaced - 1, &e) == 0);
  CHECK(l.film_steps == 1 &&
        l.image_distance_offset_steps == 2 &&
        l.focal_length_steps == 3 &&
        l.pixel_pitch_inches == 4);
  CHECK(l.correction_count == 2 &&
        l.correction_scale_ppi[1] == 3000 &&
        l.correction_tandem_steps[1] == -5);
  static const char* bad[] = {
    "abcdefghijklmnop = 1\n",
    "Film = 1\n",
    "film 1\n",
    "film =\n",
    "= 1\n",
    "film = 1 2\n",
    "correct = 2000\n",
    "correct = 2000 1 3\n",
    "correct 2000 1\n",
    "correcting = 2000 1\n",
  };
  static const char* msg[] = {
    "focus file line 1: expected key = number",
    "focus file line 1: expected key = number",
    "focus file line 1: expected key = number",
    "focus file line 1: expected key = number",
    "focus file line 1: expected key = number",
    "focus file line 1: expected key = number",
    "focus file line 1: expected correct = scale offset",
    "focus file line 1: expected correct = scale offset",
    "focus file line 1: expected correct = scale offset",
    "focus file line 1: expected key = number",
  };
  for(size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    CHECK(ft_parse_lens(&l, bad[i], strlen(bad[i]), &e) == -1);
    CHECK(strcmp(e.message, msg[i]) == 0);
  }
}

static void test_depth_of_field_matches_the_survey_within_10_percent(void) {
  CHECK(FT_DEPTH_OF_FIELD95_K == 980.0);
  CHECK_NEAR(ft_estimate_depth_of_field95_steps(&ft_lens_default, 6300, 1), 636,
             63.6);
  CHECK_NEAR(ft_estimate_depth_of_field95_steps(&ft_lens_default, 2000, 1),
             3651, 365.1);
  CHECK_NEAR(ft_estimate_depth_of_field95_steps(&ft_lens_default, 1500, 1),
             5653, 565.3);
  CHECK_NEAR(ft_estimate_depth_of_field95_steps(&ft_lens_default, 6300, 1),
             650.9, 0.5);
}

static void test_depth_of_field_scales_with_bin_and_counts_bin_0_as_1(void) {
  CHECK_NEAR(ft_estimate_depth_of_field95_steps(&ft_lens_default, 3150, 2),
             2 * ft_estimate_depth_of_field95_steps(&ft_lens_default, 3150, 1),
             1e-9);
  CHECK(ft_estimate_depth_of_field95_steps(&ft_lens_default, 3150, 0) ==
        ft_estimate_depth_of_field95_steps(&ft_lens_default, 3150, 1));
}

static void test_depth_of_field_uses_the_lens_pixel_pitch(void) {
  ft_lens l = ft_lens_default;
  double m = 2 * l.pixel_pitch_inches * 3000;
  l.pixel_pitch_inches *= 2;
  CHECK_NEAR(ft_estimate_depth_of_field95_steps(&l, 3000, 1),
             980 * (1 + m) / (m * m), 1e-9);
}

#define FP_TABLE_SMALLEST_GAP_STEPS 160231L
#define FP_TABLE_A4_REFLECTIVE_SCALE_PPI 984.0

static void test_scan_gap_min_stays_below_the_fp_tables_smallest_gap(void) {
  CHECK(FT_SCAN_GAP_MIN_STEPS < FP_TABLE_SMALLEST_GAP_STEPS);
}

static void test_explicit_positions_reach_the_fp_tables_a4_reflective_scale(
  void) {
  CHECK(FT_EXPLICIT_POSITIONS_MIN_SCALE_PPI <=
        FP_TABLE_A4_REFLECTIVE_SCALE_PPI);
}

static void test_whole_stream_is_every_byte_without_a_nul_added(void) {
  FILE* f = tmpfile();
  CHECK(f != NULL);
  fputs("abc", f);
  rewind(f);
  size_t length = 0;
  char* bytes = ft_read_whole_stream(f, &length);
  CHECK(bytes != NULL && length == 3 && memcmp(bytes, "abc", 3) == 0);
  CHECK(ferror(f) == 0);
  free(bytes);
  fclose(f);
}

static int32_t read_centre_of(const char* slot_line) {
  char text[200];
  ft_lens lens;
  ft_err e;
  snprintf(text, sizeof text, "film = 1\nw = 2\nfl = 3\np = 4\n%s", slot_line);
  CHECK(ft_parse_lens(&lens, text, strlen(text), &e) == 0);
  return lens.ccd_centre_pixel;
}

static void test_the_ccd_centre_comes_from_slot_15(void) {
  CHECK(read_centre_of("slot = 15 0 0 3960\n") == 3960);
  CHECK(read_centre_of("slot = 14 0 0 3960\n") == 4000);
  CHECK(read_centre_of("slot = 15 0 0 25800\n") == 4000);
  CHECK(read_centre_of("") == 4000);
}

int main(void) {
  test_the_ccd_centre_comes_from_slot_15();
  test_bin_is_the_largest_whose_scale_stays_at_most_6300();
  test_supported_ppi_is_525_to_6300();
  test_optics_positions_match_the_2026_10_12_fit();
  test_low_scales_add_the_survey_correction_in_tandem();
  test_lens_correction_is_linear_and_held_flat_past_the_ends();
  test_safe_positions_hold_every_scan_and_stay_short_of_the_park();
  test_crossed_carriers_are_unsafe();
  test_carrier_gap_must_be_at_least_150000_while_scanning();
  test_tandem_focus_moves_ccd_and_lens_together();
  test_sharpness_prefers_crisp_and_ignores_gain();
  test_sharpness_beats_defocus_on_a_dense_noisy_slide();
  test_focus_file_reads_from_a_stream();
  test_focus_file_without_fl_and_p_is_refused();
  test_optics_refuse_nan_scale_and_implausible_lens();
  test_default_curve_reproduces_the_eight_measured_peaks();
  test_focus_file_is_strict_and_leaves_the_lens_alone_on_failure();
  test_focus_file_from_a_buffer_reads_only_its_length();
  test_long_comment_is_fine_but_a_key_line_of_159_is_too_long();
  test_correction_scales_must_ascend();
  test_focus_lines_take_any_spacing_and_refuse_odd_keys();
  test_ccd_focal_length_moves_only_the_ccd();
  test_ccd_focal_length_must_be_positive();
  test_depth_of_field_matches_the_survey_within_10_percent();
  test_depth_of_field_scales_with_bin_and_counts_bin_0_as_1();
  test_depth_of_field_uses_the_lens_pixel_pitch();
  test_scan_gap_min_stays_below_the_fp_tables_smallest_gap();
  test_explicit_positions_reach_the_fp_tables_a4_reflective_scale();
  test_whole_stream_is_every_byte_without_a_nul_added();
  return TEST_DONE();
}
