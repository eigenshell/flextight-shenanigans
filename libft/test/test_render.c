/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_render_private.h"
#include "ft_stats.h"
#include "test/ftest.h"

static ft_render* cr;

static uint32_t rng = 12345;
static double urand(void) {
  rng = rng * 1664525u + 1013904223u;
  return (rng >> 8) / 16777216.0;
}

static uint32_t fbits(float f) {
  uint32_t b;
  memcpy(&b, &f, sizeof b);
  return b;
}

static double get_worst_encoded_lut_error(const ft_recipe* r,
                                          int log_uniform_pixel_count) {
  double worst = 0;
  ft_err e;
  int i, c;
  CHECK(ft_compile_render(r, cr, &e) == 0);
  for(i = 0; i < log_uniform_pixel_count; i++) {
    float t[3], a[3], b[3];
    for(c = 0; c < 3; c++) t[c] = (float)pow(10, -4.5 + urand() * 4.6);
    ft_apply_render(cr, t, a, 1);
    ft_render_pixel_directly(r, t, b);
    for(c = 0; c < 3; c++) {
      double d = fabs(ft_encode_srgb(a[c]) - ft_encode_srgb(b[c]));
      if(d > worst) worst = d;
    }
  }
  {
    static const float odd[] = {0, -1, 1e-6f, 1.26f, 1.3f, 2, (float)INFINITY};
    for(i = 0; i < (int)(sizeof odd / sizeof *odd); i++) {
      float t[3], a[3], b[3];
      for(c = 0; c < 3; c++) t[c] = odd[i];
      ft_apply_render(cr, t, a, 1);
      ft_render_pixel_directly(r, t, b);
      for(c = 0; c < 3; c++) {
        double d = fabs(ft_encode_srgb(a[c]) - ft_encode_srgb(b[c]));
        if(d > worst) worst = d;
      }
    }
  }
  return worst;
}

static float render_channel_directly(const ft_recipe* r, float t0, float t1,
                                     float t2, int c) {
  float t[3], o[3];
  t[0] = t0;
  t[1] = t1;
  t[2] = t2;
  ft_render_pixel_directly(r, t, o);
  return o[c];
}

static const float ID[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
static ft_recipe r, q;
static ft_err e;

static void test_lut_layout_constants_match_the_float_bit_patterns(void) {
  CHECK(fbits((float)FT_TRANSMITTANCE_FLOOR_DENSITY_4_5) >>
          FT_RENDER_INPUT_SHIFT ==
        FT_RENDER_INPUT_FIRST_KEY);
  CHECK((fbits(FT_RENDER_MAX_TRANSMITTANCE) >> FT_RENDER_INPUT_SHIFT) -
          FT_RENDER_INPUT_FIRST_KEY +
          2 ==
        FT_RENDER_INPUT_SIZE);
}

static void test_input_nodes_double_every_1024_nodes(void) {
  CHECK(ft_get_render_input_node_transmittance(1024) ==
        2 * ft_get_render_input_node_transmittance(0));
  CHECK(ft_get_render_input_node_transmittance(3 * 1024 + 5) ==
        8 * ft_get_render_input_node_transmittance(5));
}

static void test_defaults_validate_each_bad_field_is_named_and_compile_checks(
  void) {
  int c;
  for(c = FT_RENDER_NEGATIVE; c <= FT_RENDER_BW; c++) {
    ft_init_recipe(&r, (ft_render_mode)c);
    CHECK(ft_validate_recipe(&r, &e) == 0);
  }
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  q = r;
  q.base_or_slide_black_density[1] = 5;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "base g"));
  q = r;
  q.highlight_above_base_density[2] = 0.01f;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "range b"));
  q = r;
  q.filtration_cc[0] = 51;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "tint r"));
  q = r;
  q.print_exposure_stops = 6.5f;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "exposure"));
  q = r;
  q.paper_grade = 0.1f;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "grade"));
  q = r;
  q.paper_black_density = 0;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "paper"));
  q = r;
  q.bw_luminance_weights[0] = 0.5f;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "weights"));
  q = r;
  q.scanner_to_rec2020[4] = (float)NAN;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "matrix"));
  q = r;
  q.print_exposure_stops = (float)NAN;
  CHECK(ft_validate_recipe(&q, &e) == -1);
  q = r;
  q.mode = (ft_render_mode)7;
  CHECK(ft_validate_recipe(&q, &e) == -1);
  CHECK(ft_compile_render(&q, cr, &e) == -1);
  ft_init_recipe(&q, FT_RENDER_BW);
  q.filtration_cc[1] = 5;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "b&w"));
  ft_init_recipe(&q, FT_RENDER_SLIDE);
  q.base_or_slide_black_density[0] = 0.05f;
  CHECK(ft_validate_recipe(&q, &e) == -1 && strstr(e.message, "slide"));
}

static void test_compiled_luts_match_the_direct_maths_within_2_of_65535(void) {
  ft_recipe s[6];
  int i;
  ft_init_recipe(&s[0], FT_RENDER_NEGATIVE);
  s[0].base_or_slide_black_density[0] = 0.25f;
  s[0].base_or_slide_black_density[1] = 0.6f;
  s[0].base_or_slide_black_density[2] = 0.9f;
  s[0].highlight_above_base_density[0] = 0.9f;
  s[0].highlight_above_base_density[2] = 1.1f;
  s[0].print_exposure_stops = 0.5f;
  s[1] = s[0];
  s[1].print_exposure_stops = -2;
  s[1].filtration_cc[0] = 50;
  s[1].filtration_cc[1] = -50;
  s[1].filtration_cc[2] = 30;
  s[2] = s[0];
  s[2].highlight_above_base_density[0] = s[2].highlight_above_base_density[1] =
    s[2].highlight_above_base_density[2] = 0.35f;
  s[2].paper_grade = 5;
  s[2].paper_black_density = 4;
  ft_init_recipe(&s[3], FT_RENDER_SLIDE);
  s[3].base_or_slide_black_density[0] = 3.2f;
  s[3].base_or_slide_black_density[1] = 3.0f;
  s[3].base_or_slide_black_density[2] = 2.9f;
  s[3].print_exposure_stops = 1;
  s[3].filtration_cc[2] = -20;
  s[4] = s[3];
  s[4].filtration_cc[0] = 25;
  ft_init_recipe(&s[5], FT_RENDER_BW);
  s[5].base_or_slide_black_density[0] = s[5].base_or_slide_black_density[1] =
    s[5].base_or_slide_black_density[2] = 0.2f;
  s[5].highlight_above_base_density[1] = 1.2f;
  s[5].paper_grade = 2.5f;
  for(i = 0; i < 6; i++) {
    CHECK_NEAR(get_worst_encoded_lut_error(&s[i], 100000), 0, 2.0 / 65535);
  }
}

static float g0, g1, g2;

static void set_up_negative_with_mid_grey_half_the_range_above_base(void) {
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  r.base_or_slide_black_density[0] = 0.25f;
  r.base_or_slide_black_density[1] = 0.6f;
  r.base_or_slide_black_density[2] = 0.9f;
  g0 = (float)pow(10, -(0.25 + 0.5));
  g1 = (float)pow(10, -(0.6 + 0.5));
  g2 = (float)pow(10, -(0.9 + 0.5));
}

static void test_neutral_grey_stays_neutral(void) {
  CHECK_NEAR(render_channel_directly(&r, g0, g1, g2, 0),
             render_channel_directly(&r, g0, g1, g2, 1), 1e-5);
  CHECK_NEAR(render_channel_directly(&r, g0, g1, g2, 2),
             render_channel_directly(&r, g0, g1, g2, 1), 1e-5);
}

static void test_mid_grey_sits_mid_paper_at_1_d(void) {
  double mid_paper_density = 0 + (2 - 0) * 0.5;
  CHECK_NEAR(render_channel_directly(&r, g0, g1, g2, 1),
             pow(10, -mid_paper_density), 1e-6);
}

static void test_film_base_prints_on_the_sigmoid_at_half_a_range(void) {
  double steepness_at_grade_1_5 = 4 * 1.5;
  double blackness = 1 / (1 + exp(-steepness_at_grade_1_5 * 0.5));
  CHECK_NEAR(
    render_channel_directly(&r, (float)pow(10, -0.25), (float)pow(10, -0.6),
                            (float)pow(10, -0.9), 1),
    pow(10, -2 * blackness), 1e-6);
}

static void test_a_positive_tint_adds_that_colour(void) {
  q = r;
  q.filtration_cc[0] = 20;
  CHECK(render_channel_directly(&q, g0, g1, g2, 0) /
          render_channel_directly(&q, g0, g1, g2, 1) >
        1.2);
  q = r;
  q.filtration_cc[2] = -20;
  CHECK(render_channel_directly(&q, g0, g1, g2, 2) <
        render_channel_directly(&q, g0, g1, g2, 1) * 0.85);
}

static void test_equal_tint_on_all_three_is_tint_over_100_log2_stops(void) {
  float a, b;
  q = r;
  q.filtration_cc[0] = q.filtration_cc[1] = q.filtration_cc[2] = 15;
  a = render_channel_directly(&q, g0, g1, g2, 1);
  q = r;
  q.print_exposure_stops = (float)(0.15 / log10(2));
  b = render_channel_directly(&q, g0, g1, g2, 1);
  CHECK_NEAR(a, b, 1e-6);
}

static void test_more_exposure_is_brighter(void) {
  q = r;
  q.print_exposure_stops = 1;
  CHECK(render_channel_directly(&q, g0, g1, g2, 1) >
        render_channel_directly(&r, g0, g1, g2, 1));
}

static void test_the_paper_runs_monotone_from_black_at_base_to_white(void) {
  float prev = 2;
  int i;
  for(i = 0; i <= 300; i++) {
    double density_above_base = i / 100.0;
    float v =
      render_channel_directly(&r, (float)pow(10, -(0.25 + density_above_base)),
                              (float)pow(10, -(0.6 + density_above_base)),
                              (float)pow(10, -(0.9 + density_above_base)), 1);
    CHECK(v >= prev - 1e-7 || i == 0);
    if(i == 0) CHECK(v < 0.02);
    prev = v;
  }
  CHECK(prev > 0.95);
}

static void test_a_slide_black_prints_0_and_tint_is_an_exact_gain(void) {
  ft_init_recipe(&r, FT_RENDER_SLIDE);
  memcpy(r.scanner_to_rec2020, ID, sizeof ID);
  r.base_or_slide_black_density[0] = r.base_or_slide_black_density[1] =
    r.base_or_slide_black_density[2] = 3;
  CHECK_NEAR(render_channel_directly(&r, 1e-3f, 1e-3f, 1e-3f, 0), 0, 1e-7);
  float t = 0.2f, a = render_channel_directly(&r, t, t, t, 0);
  q = r;
  q.filtration_cc[0] = 20;
  CHECK_NEAR(render_channel_directly(&q, t, t, t, 0) / a, pow(10, 0.2), 1e-4);
  q = r;
  q.print_exposure_stops = -1;
  CHECK_NEAR(render_channel_directly(&q, t, t, t, 1) / a, 0.5, 1e-4);
}

static void test_bw_folds_the_base_and_prints_r_equal_g_equal_b(void) {
  int i, c;
  ft_init_recipe(&r, FT_RENDER_BW);
  float d[3] = {0.3f, 0.3f, 0.3f};
  ft_set_recipe_base(&r, d);
  CHECK_NEAR(r.base_or_slide_black_density[0], 0.3, 1e-5);
  CHECK_NEAR(r.base_or_slide_black_density[2], 0.3, 1e-5);
  float nd[3] = {0.5f, (float)NAN, 0.7f};
  ft_set_recipe_base(&r, nd);
  CHECK_NEAR(r.base_or_slide_black_density[0], 0.3, 1e-5);
  CHECK_NEAR(r.base_or_slide_black_density[1], 0.3, 1e-5);
  CHECK_NEAR(r.base_or_slide_black_density[2], 0.3, 1e-5);
  CHECK(ft_compile_render(&r, cr, &e) == 0);
  for(i = 0; i < 1000; i++) {
    float t[3], o[3];
    for(c = 0; c < 3; c++) t[c] = (float)pow(10, -urand() * 3);
    ft_apply_render(cr, t, o, 1);
    CHECK(o[0] == o[1] && o[1] == o[2]);
  }
}

static void test_nan_and_inf_stay_out_nan_is_the_floor_and_in_place_matches(
  void) {
  int i;
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  CHECK(ft_compile_render(&r, cr, &e) == 0);
  float bad[9] = {
    (float)NAN, (float)NAN, (float)NAN, (float)INFINITY, -(float)INFINITY, -1,
    0,          2,          0.01f};
  float o[9],
    floor_px[3] = {(float)FT_TRANSMITTANCE_FLOOR_DENSITY_4_5,
                   (float)FT_TRANSMITTANCE_FLOOR_DENSITY_4_5,
                   (float)FT_TRANSMITTANCE_FLOOR_DENSITY_4_5},
    fo[3];
  ft_apply_render(cr, bad, o, 3);
  for(i = 0; i < 9; i++) CHECK(isfinite(o[i]) && o[i] >= 0 && o[i] <= 1);
  ft_apply_render(cr, floor_px, fo, 1);
  CHECK(o[0] == fo[0]);
  ft_apply_render(cr, bad, bad, 3);
  for(i = 0; i < 9; i++) CHECK(bad[i] == o[i]);
}

static void test_init_recipe_is_neutral_for_each_mode(void) {
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  CHECK(r.base_or_slide_black_density[0] == 0 &&
        r.highlight_above_base_density[2] == 1);
  CHECK(r.print_exposure_stops == 0 &&
        r.filtration_cc[0] == 0 &&
        r.filtration_cc[1] == 0 &&
        r.filtration_cc[2] == 0);
  CHECK(r.paper_grade == 1.5f &&
        r.paper_white_density == 0 &&
        r.paper_black_density == 2.0f);
  CHECK(r.bw_luminance_weights[0] == 0.2126f &&
        r.bw_luminance_weights[1] == 0.7152f &&
        r.bw_luminance_weights[2] == 0.0722f);
  CHECK(r.scanner_to_rec2020[0] == 0.6274038959f &&
        r.scanner_to_rec2020[8] == 0.8955952532f);
  ft_init_recipe(&r, FT_RENDER_SLIDE);
  CHECK(r.base_or_slide_black_density[0] == 3.0f &&
        r.base_or_slide_black_density[2] == 3.0f);
}

static void test_bw_compile_zeroes_the_unused_channel_tables(void) {
  ft_init_recipe(&r, FT_RENDER_BW);
  memset(cr, 0xff, sizeof *cr);
  CHECK(ft_compile_render(&r, cr, &e) == 0);
  for(int channel = 0; channel < 3; channel += 2) {
    bool is_zero = true;
    for(int index = 0; index < FT_RENDER_INPUT_SIZE; index++) {
      if(cr->film_to_linear[channel][index] != 0) is_zero = false;
    }
    CHECK(is_zero);
    CHECK(cr->output_curve[channel][FT_RENDER_OUTPUT_CURVE_SIZE - 1] == 0);
  }
}

static void test_print_position_is_0_at_mid_grey_and_positive_towards_black(
  void) {
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  CHECK_NEAR(ft_get_print_position(&r, 1, pow(10, -0.5)), 0, 1e-12);
  CHECK(ft_get_print_position(&r, 1, pow(10, -0.1)) > 0);
  CHECK(ft_get_print_position(&r, 1, pow(10, -0.9)) < 0);
}

int main(void) {
  cr = ft_new_render();
  CHECK(cr != NULL);
  test_lut_layout_constants_match_the_float_bit_patterns();
  test_input_nodes_double_every_1024_nodes();
  test_defaults_validate_each_bad_field_is_named_and_compile_checks();
  test_compiled_luts_match_the_direct_maths_within_2_of_65535();
  set_up_negative_with_mid_grey_half_the_range_above_base();
  test_neutral_grey_stays_neutral();
  test_mid_grey_sits_mid_paper_at_1_d();
  test_film_base_prints_on_the_sigmoid_at_half_a_range();
  test_a_positive_tint_adds_that_colour();
  test_equal_tint_on_all_three_is_tint_over_100_log2_stops();
  test_more_exposure_is_brighter();
  test_the_paper_runs_monotone_from_black_at_base_to_white();
  test_a_slide_black_prints_0_and_tint_is_an_exact_gain();
  test_bw_folds_the_base_and_prints_r_equal_g_equal_b();
  test_nan_and_inf_stay_out_nan_is_the_floor_and_in_place_matches();
  test_init_recipe_is_neutral_for_each_mode();
  test_bw_compile_zeroes_the_unused_channel_tables();
  test_print_position_is_0_at_mid_grey_and_positive_towards_black();
  ft_free_render(cr);
  return TEST_DONE();
}
