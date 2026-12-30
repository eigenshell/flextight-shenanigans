/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_pm.h"
#include "ft_print_private.h"
#include "ft_render_auto.h"
#include "test/ftest.h"

static ft_render* ref;
static ft_print_render* pr;
static ft_range_status range_status[3];

static uint32_t rng = 7;
static double urand(void) {
  rng = rng * 1664525u + 1013904223u;
  return ((rng >> 8) + 0.5) / 16777216.0;
}
static double gauss(void) {
  return sqrt(-2 * log(urand())) * cos(6.283185307179586 * urand());
}

enum { W = 480, H = 120, STEPS = 12 };
static const float BASE[3] = {0.25f, 0.6f, 0.9f};
static const double GAMMA[3] = {0.55, 0.62, 0.70};

static void fill_noisy_grey_ramp_negative(ft_image* im,
                                          double brightest_exposure) {
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++) {
      int s = x * STEPS / W;
      double ex = brightest_exposure * pow(10, -2 + 2.0 * s / (STEPS - 1));
      for(c = 0; c < 3; c++) {
        double d = BASE[c] + GAMMA[c] * log10(ex / 0.002);
        double t = pow(10, -d), sig = sqrt(0.0005 * 0.0005 + t / 6000);
        im->pixels[3 * (y * W + x) + c] = (float)(t + sig * gauss());
      }
    }
}

static const ft_emulsion CLASSIC = {"test-classic",
                                    "Test classic",
                                    FT_RENDER_NEGATIVE,
                                    &ft_film_module_classic,
                                    NULL,
                                    &ft_balance_module_classic,
                                    NULL,
                                    &ft_print_module_classic,
                                    NULL,
                                    &ft_output_module_classic,
                                    NULL,
                                    NULL};
static const ft_emulsion CLASSIC_SLIDE = {"test-slide",
                                          "Test slide",
                                          FT_RENDER_SLIDE,
                                          &ft_film_module_classic,
                                          NULL,
                                          &ft_balance_module_classic,
                                          NULL,
                                          &ft_print_module_classic,
                                          NULL,
                                          &ft_output_module_classic,
                                          NULL,
                                          NULL};
static const ft_stock_film_parameters STOCK_ROLL = {1.2f, 0, {1, 1, 1}};
static const ft_stock_film_parameters STOCK_FIXED = {1.2f, 1, {1.1f, 1, 0.9f}};
static const ft_emulsion STOCK = {"test-stock",
                                  "Test stock",
                                  FT_RENDER_NEGATIVE,
                                  &ft_film_module_stock,
                                  &STOCK_ROLL,
                                  &ft_balance_module_classic,
                                  NULL,
                                  &ft_print_module_classic,
                                  NULL,
                                  &ft_output_module_classic,
                                  NULL,
                                  NULL};
static const ft_emulsion STOCK_FIX = {"test-fixed",
                                      "Test fixed",
                                      FT_RENDER_NEGATIVE,
                                      &ft_film_module_stock,
                                      &STOCK_FIXED,
                                      &ft_balance_module_classic,
                                      NULL,
                                      &ft_print_module_classic,
                                      NULL,
                                      &ft_output_module_classic,
                                      NULL,
                                      NULL};
static const ft_emulsion STOCK_SLIDE = {"test-stock-slide",
                                        "Test stock slide",
                                        FT_RENDER_SLIDE,
                                        &ft_film_module_stock,
                                        &STOCK_ROLL,
                                        &ft_balance_module_classic,
                                        NULL,
                                        &ft_print_module_classic,
                                        NULL,
                                        &ft_output_module_classic,
                                        NULL,
                                        NULL};
static const ft_emulsion BW = {"test-bw",    "Test b&w",
                               FT_RENDER_BW, &ft_film_module_stock,
                               &STOCK_ROLL,  &ft_balance_module_classic,
                               NULL,         &ft_print_module_classic,
                               NULL,         &ft_output_module_classic,
                               NULL,         NULL};

static double lift(const ft_recipe* r, int c) {
  return r->print_exposure_stops * log10(2) + r->filtration_cc[c] / 100.0;
}

static void one_frame(const ft_emulsion* em, const ft_image* im, ft_cmyd k,
                      ft_recipe* r) {
  const ft_image* one[1];
  ft_print_frame fr;
  ft_print_roll roll;
  ft_err e;
  one[0] = im;
  CHECK(ft_measure_print_roll(em, BASE, one, 1, &fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(em, &roll, &fr, k, r, NULL, NULL, &e) == 0);
}

static const ft_cmyd NONE = {0, 0, 0, 0};
static const ft_image* one[1];
static ft_image im, underexposed, flat, past_floor, out1, out2;
static ft_recipe r, a;
static ft_err e;

static void test_the_classic_chain_is_estimate_recipe_bit_for_bit(void) {
  ft_init_recipe(&a, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&a, BASE);
  CHECK(ft_estimate_recipe(one, 1, &a, range_status, &e) == 0);
  one_frame(&CLASSIC, &im, NONE, &r);
  CHECK(memcmp(&r, &a, sizeof r) == 0);
  CHECK(ft_compile_render(&a, ref, &e) == 0);
  CHECK(ft_compile_print(&CLASSIC, &r, (ft_tone){0, 0, 0, 0}, pr, &e) == 0);
  CHECK(pr->kind == FT_PRINT_KIND_RENDER);
  ft_apply_render(ref, im.pixels, out1.pixels, (size_t)W * H);
  ft_apply_print(pr, im.pixels, out2.pixels, (size_t)W * H);
  CHECK(memcmp(out1.pixels, out2.pixels, sizeof(float) * 3 * W * H) == 0);
}

static void test_the_classic_slide_chain_is_estimate_recipe_too(void) {
  static const float BLACK[3] = {3.0f, 3.1f, 3.2f};
  ft_print_frame fr;
  ft_print_roll roll;
  ft_init_recipe(&a, FT_RENDER_SLIDE);
  ft_set_recipe_base(&a, BLACK);
  CHECK(ft_estimate_recipe(one, 1, &a, range_status, &e) == 0);
  CHECK(ft_measure_print_roll(&CLASSIC_SLIDE, BLACK, one, 1, &fr, &roll, &e) ==
        0);
  CHECK(ft_make_print_recipe(&CLASSIC_SLIDE, &roll, &fr, NONE, &r, NULL, NULL,
                             &e) == 0);
  CHECK(memcmp(&r, &a, sizeof r) == 0);
}

static void test_3_clicks_are_0_025_d_and_one_of_each_colour_is_one_density(
  void) {
  ft_cmyd cmy = {1, 1, 1, 0}, d1 = {0, 0, 0, 1};
  ft_recipe r0, r1, r2;
  int c;
  one_frame(&CLASSIC, &im, NONE, &r0);
  one_frame(&CLASSIC, &im, cmy, &r1);
  one_frame(&CLASSIC, &im, d1, &r2);
  for(c = 0; c < 3; c++) {
    CHECK_NEAR(lift(&r1, c), lift(&r2, c), 1e-6);
    CHECK_NEAR(lift(&r2, c) - lift(&r0, c), -FT_PRINT_CLICK_DENSITY, 1e-6);
  }
  CHECK_NEAR(3 * FT_PRINT_CLICK_DENSITY, 0.025, 1e-15);
}

static void test_36_density_clicks_are_0_3_d_a_stop(void) {
  ft_cmyd d36 = {0, 0, 0, 36};
  ft_recipe r0, r1;
  one_frame(&CLASSIC, &im, NONE, &r0);
  one_frame(&CLASSIC, &im, d36, &r1);
  CHECK_NEAR(lift(&r1, 1) - lift(&r0, 1), -0.3, 1e-6);
  CHECK_NEAR(r1.print_exposure_stops - r0.print_exposure_stops, -1, 0.004);
}

static void test_3_colour_clicks_take_2_5_cc_of_their_complement(void) {
  ft_cmyd cc = {3, 0, 0, 0}, mm = {0, 3, 0, 0}, yy = {0, 0, 3, 0};
  ft_recipe r0, r1;
  one_frame(&CLASSIC, &im, NONE, &r0);
  one_frame(&CLASSIC, &im, cc, &r1);
  CHECK_NEAR(r1.filtration_cc[0] - r0.filtration_cc[0], -2.5, 1e-6);
  CHECK(r1.filtration_cc[1] == r0.filtration_cc[1] &&
        r1.filtration_cc[2] == r0.filtration_cc[2]);
  CHECK(r1.print_exposure_stops == r0.print_exposure_stops);
  one_frame(&CLASSIC, &im, mm, &r1);
  CHECK_NEAR(r1.filtration_cc[1] - r0.filtration_cc[1], -2.5, 1e-6);
  one_frame(&CLASSIC, &im, yy, &r1);
  CHECK_NEAR(r1.filtration_cc[2] - r0.filtration_cc[2], -2.5, 1e-6);
}

static void test_on_the_print_cyan_takes_red_out_and_density_darkens(void) {
  float t[3], o0[3], o1[3];
  ft_recipe r0, r1;
  int c;
  one_frame(&CLASSIC, &im, NONE, &r0);
  for(c = 0; c < 3; c++) t[c] = (float)pow(10, -(BASE[c] + GAMMA[c] * 1.4));
  ft_render_pixel_directly(&r0, t, o0);
  one_frame(&CLASSIC, &im, (ft_cmyd){12, 0, 0, 0}, &r1);
  ft_render_pixel_directly(&r1, t, o1);
  CHECK(o1[0] < o0[0] - 0.01);
  one_frame(&CLASSIC, &im, (ft_cmyd){0, 0, 0, 12}, &r1);
  ft_render_pixel_directly(&r1, t, o1);
  for(c = 0; c < 3; c++) CHECK(o1[c] < o0[c] - 0.01);
}

static void test_clicks_beyond_297_and_colour_clicks_on_bw_are_refused(void) {
  ft_print_frame fr;
  ft_print_roll roll;
  CHECK(ft_measure_print_roll(&CLASSIC, BASE, one, 1, &fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&CLASSIC, &roll, &fr, (ft_cmyd){298, 0, 0, 0}, &r,
                             NULL, NULL, &e) == -1);
  CHECK(strcmp(e.message, "cmyd: C 298 is out of range (-297..297)") == 0);
  CHECK(ft_check_print_clicks(&CLASSIC, (ft_cmyd){0, 0, 0, -298}, &e) == -1);
  CHECK(strcmp(e.message, "cmyd: D -298 is out of range (-297..297)") == 0);
  CHECK(ft_check_print_clicks(&BW, (ft_cmyd){0, 1, 0, 0}, &e) == -1);
  CHECK(strcmp(e.message,
               "cmyd: test-bw is black and white: C, M and Y "
               "must be 0") == 0);
  CHECK(ft_check_print_clicks(&BW, (ft_cmyd){0, 0, 0, -297}, &e) == 0);
}

static void test_a_tint_beyond_50_cc_is_clamped_and_reported(void) {
  ft_print_frame fr;
  ft_print_roll roll;
  bool clamped = true;
  CHECK(ft_measure_print_roll(&CLASSIC, BASE, one, 1, &fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&CLASSIC, &roll, &fr, (ft_cmyd){90, 0, 0, 0}, &r,
                             NULL, &clamped, &e) == 0);
  CHECK(clamped == true && r.filtration_cc[0] == -50);
  CHECK(ft_validate_recipe(&r, &e) == 0);
  CHECK(ft_make_print_recipe(&CLASSIC, &roll, &fr, (ft_cmyd){60, 0, 0, 0}, &r,
                             NULL, &clamped, &e) == 0);
  CHECK(clamped == false && r.filtration_cc[0] == -50);
}

static const ft_image* roll2[2];
static ft_print_frame fr2[2];
static ft_print_roll roll;

static void test_classic_stretches_a_thin_frame_to_its_own_range(void) {
  ft_recipe r0, r1;
  CHECK(ft_measure_print_roll(&CLASSIC, BASE, roll2, 2, fr2, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&CLASSIC, &roll, &fr2[0], NONE, &r0, NULL, NULL,
                             &e) == 0);
  CHECK(ft_make_print_recipe(&CLASSIC, &roll, &fr2[1], NONE, &r1, NULL, NULL,
                             &e) == 0);
  CHECK(r1.highlight_above_base_density[1] <
        0.7 * r0.highlight_above_base_density[1]);
}

static void test_stock_prints_every_frame_at_scale_times_the_roll_median_ratio(
  void) {
  ft_recipe r0, r1;
  int c;
  CHECK(ft_measure_print_roll(&STOCK, BASE, roll2, 2, fr2, &roll, &e) == 0);
  CHECK(roll.has_roll_range);
  CHECK(ft_make_print_recipe(&STOCK, &roll, &fr2[0], NONE, &r0, NULL, NULL,
                             &e) == 0);
  CHECK(ft_make_print_recipe(&STOCK, &roll, &fr2[1], NONE, &r1, NULL, NULL,
                             &e) == 0);
  CHECK(memcmp(r0.highlight_above_base_density, r1.highlight_above_base_density,
               sizeof r0.highlight_above_base_density) == 0);
  CHECK_NEAR(r0.highlight_above_base_density[1], 1.2, 1e-6);
  for(c = 0; c < 3; c += 2)
    CHECK_NEAR(
      r0.highlight_above_base_density[c] / r0.highlight_above_base_density[1],
      GAMMA[c] / GAMMA[1], 0.05);
}

static void test_a_fixed_ratio_gives_exactly_scale_times_ratio(void) {
  ft_recipe r1;
  CHECK(ft_measure_print_roll(&STOCK_FIX, BASE, roll2, 2, fr2, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&STOCK_FIX, &roll, &fr2[1], NONE, &r1, NULL, NULL,
                             &e) == 0);
  CHECK(r1.highlight_above_base_density[0] == 1.2f * 1.1f &&
        r1.highlight_above_base_density[1] == 1.2f &&
        r1.highlight_above_base_density[2] == 1.2f * 0.9f);
}

static void test_bw_stock_has_a_luminance_base_one_range_and_no_tint(void) {
  ft_recipe r1;
  CHECK(ft_measure_print_roll(&BW, BASE, roll2, 2, fr2, &roll, &e) == 0);
  CHECK(roll.base_or_slide_black_density[0] ==
          roll.base_or_slide_black_density[1] &&
        roll.base_or_slide_black_density[1] ==
          roll.base_or_slide_black_density[2]);
  CHECK(ft_make_print_recipe(&BW, &roll, &fr2[0], (ft_cmyd){0, 0, 0, 3}, &r1,
                             NULL, NULL, &e) == 0);
  CHECK(r1.highlight_above_base_density[0] == 1.2f &&
        r1.highlight_above_base_density[2] == 1.2f);
  CHECK(r1.filtration_cc[0] == 0 &&
        r1.filtration_cc[1] == 0 &&
        r1.filtration_cc[2] == 0);
  CHECK(ft_validate_recipe(&r1, &e) == 0);
}

static void test_stock_film_gives_a_slide_roll_no_range(void) {
  static const float BLACK[3] = {3.0f, 3.0f, 3.0f};
  CHECK(ft_measure_print_roll(&STOCK_SLIDE, BLACK, roll2, 2, fr2, &roll, &e) ==
        0);
  CHECK(roll.has_roll_range == false);
}

static void fill_flat(ft_image* image, const float density[3]) {
  for(size_t k = 0; k < (size_t)W * H * 3; k++)
    image->pixels[k] = (float)pow(10, -density[k % 3]);
}

static const float ZERO[3] = {0, 0, 0};

static void test_the_estimate_says_which_ranges_it_measured(void) {
  const ft_image* frame[1] = {&im};
  ft_range_status s[3];
  ft_init_recipe(&a, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&a, BASE);
  CHECK(ft_estimate_recipe(frame, 1, &a, s, &e) == 0);
  CHECK(s[0] == FT_RANGE_MEASURED &&
        s[1] == FT_RANGE_MEASURED &&
        s[2] == FT_RANGE_MEASURED);
  frame[0] = &flat;
  CHECK(ft_estimate_recipe(frame, 1, &a, s, &e) == 0);
  CHECK(s[0] == FT_RANGE_AT_FLOOR &&
        s[1] == FT_RANGE_AT_FLOOR &&
        s[2] == FT_RANGE_AT_FLOOR);
  frame[0] = &past_floor;
  ft_init_recipe(&a, FT_RENDER_NEGATIVE);
  CHECK(ft_estimate_recipe(frame, 1, &a, s, &e) == 0);
  CHECK(s[1] == FT_RANGE_MEASURED && s[2] == FT_RANGE_AT_CEILING);
  ft_init_recipe(&a, FT_RENDER_SLIDE);
  CHECK(ft_estimate_recipe(frame, 1, &a, s, &e) == 0);
  CHECK(s[0] == FT_RANGE_NOT_MEASURED && s[2] == FT_RANGE_NOT_MEASURED);
}

static void test_stock_leaves_a_frame_without_highlights_out_of_the_median(
  void) {
  const ft_image* three[3] = {&im, &flat, &underexposed};
  ft_print_frame frames[3];
  ft_print_roll with_flat;
  CHECK(ft_measure_print_roll(&STOCK, BASE, roll2, 2, fr2, &roll, &e) == 0);
  CHECK(ft_measure_print_roll(&STOCK, BASE, three, 3, frames, &with_flat, &e) ==
        0);
  CHECK(memcmp(roll.roll_range_density, with_flat.roll_range_density,
               sizeof roll.roll_range_density) == 0);
}

static void test_a_range_never_measured_is_refused_not_guessed(void) {
  const ft_image* frame[1] = {&flat};
  ft_print_frame fr;
  CHECK(ft_measure_print_roll(&STOCK, BASE, frame, 1, &fr, &roll, &e) == -1);
  CHECK(strcmp(e.message, "print: no green highlight above the film base") ==
        0);
  CHECK(ft_measure_print_roll(&CLASSIC, BASE, frame, 1, &fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&CLASSIC, &roll, &fr, NONE, &r, NULL, NULL, &e) ==
        -1);
  CHECK(strcmp(e.message, "print: no red highlight above the film base") == 0);
  CHECK(ft_measure_print_roll(&STOCK_FIX, BASE, frame, 1, &fr, &roll, &e) == 0);
  CHECK(ft_measure_print_roll(&BW, BASE, frame, 1, &fr, &roll, &e) == 0);
  frame[0] = &past_floor;
  CHECK(ft_measure_print_roll(&STOCK, ZERO, frame, 1, &fr, &roll, &e) == -1);
  CHECK(strcmp(e.message, "print: blue highlight over 4.5 D") == 0);
}

static void test_a_roll_needs_at_least_one_frame(void) {
  ft_print_frame fr[1];
  CHECK(ft_measure_print_roll(&CLASSIC, BASE, one, 0, fr, &roll, &e) == -1);
  CHECK(strcmp(e.message, "print: 0 frames (1..64)") == 0);
}

static void test_the_stats_proxy_is_512_px_on_the_long_side_never_upscaled(
  void) {
  uint32_t pw, ph;
  ft_get_print_proxy_size(6000, 4000, &pw, &ph);
  CHECK(pw == 512 && ph == 341);
  ft_get_print_proxy_size(3000, 4500, &pw, &ph);
  CHECK(pw == 341 && ph == 512);
  ft_get_print_proxy_size(400, 300, &pw, &ph);
  CHECK(pw == 400 && ph == 300);
}

static void test_median_of_odd_and_even_counts(void) {
  double v[4] = {3, 1, 2, 10};
  CHECK(ft_sort_and_get_print_median(v, 3) == 2);
  v[0] = 3;
  v[1] = 1;
  v[2] = 2;
  CHECK(ft_sort_and_get_print_median(v, 4) == 2.5);
}

static void test_median_sorts_its_values_in_place(void) {
  double v[3] = {3, 1, 2};
  CHECK(ft_sort_and_get_print_median(v, 3) == 2);
  CHECK(v[0] == 1 && v[1] == 2 && v[2] == 3);
}

static void test_print_tables_name_the_kind(void) {
  ft_print_tables t;
  ft_recipe recipe;
  ft_err err;
  ft_init_recipe(&recipe, FT_RENDER_NEGATIVE);
  CHECK(ft_compile_print(&CLASSIC, &recipe, (ft_tone){0, 0, 0, 0}, pr, &err) ==
        0);
  ft_borrow_print_tables(pr, &t);
  CHECK(t.is_finish == 0 && t.has_colour_stage == 0);
  CHECK(t.is_black_and_white == 0);
  CHECK(t.cube_nodes_or_null_without_colour_stage == NULL);
  CHECK(t.film_to_linear == &pr->compiled.render.film_to_linear[0][0]);
  CHECK(t.output_curve == &pr->compiled.render.output_curve[0][0]);
  CHECK(t.scanner_to_rec2020 == pr->compiled.render.scanner_to_rec2020);
  CHECK(t.bw_luminance_weights == pr->compiled.render.bw_luminance_weights);

  ft_finish_parameters finish = ft_finish_neutral;
  finish.saturation_factor = 1.1f;
  ft_print_module_finish.set_recipe_paper(&finish, &recipe);
  CHECK(ft_print_module_finish.compile(&finish, &recipe, pr, &err) == 0);
  ft_borrow_print_tables(pr, &t);
  CHECK(t.is_finish == 1 && t.has_colour_stage == 1);
  CHECK(t.is_black_and_white == 0);
  CHECK(t.cube_nodes_or_null_without_colour_stage == pr->compiled.finish.nodes);
  CHECK(t.film_to_linear == &pr->compiled.finish.render.film_to_linear[0][0]);

  ft_init_recipe(&recipe, FT_RENDER_BW);
  CHECK(ft_compile_print(&BW, &recipe, (ft_tone){0, 0, 0, 0}, pr, &err) == 0);
  ft_borrow_print_tables(pr, &t);
  CHECK(t.is_black_and_white == 1 && t.is_finish == 0);

  ft_init_recipe(&recipe, FT_RENDER_NEGATIVE);
  CHECK(ft_print_module_finish.compile(&ft_finish_neutral, &recipe, pr, &err) ==
        0);
  ft_borrow_print_tables(pr, &t);
  CHECK(t.is_finish == 1 &&
        t.has_colour_stage == 0 &&
        t.cube_nodes_or_null_without_colour_stage == NULL);
}

enum { GREEN_CHANNEL_THE_BW_PRINT_USES = 1 };

static uint32_t count_output_curve_entries_apart_from_the_square_gpu_js_uses(
  const ft_print_tables* tables) {
  uint32_t apart = 0;
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(tables->is_black_and_white && channel != GREEN_CHANNEL_THE_BW_PRINT_USES)
      continue;
    const float* curve =
      tables->output_curve + (size_t)channel * FT_RENDER_OUTPUT_CURVE_SIZE;
    for(uint32_t index = 0; index < FT_RENDER_OUTPUT_CURVE_SIZE; index++) {
      double square_root = (double)index / (FT_RENDER_OUTPUT_CURVE_SIZE - 1);
      double square = square_root * square_root;
      float want = (float)(square > 1.0 ? 1.0 : square);
      if(curve[index] != want) apart++;
    }
  }
  return apart;
}

static void test_output_curve_is_the_clipped_square_gpu_js_recomputes(void) {
  ft_print_tables t;
  ft_recipe recipe;
  ft_err err;
  ft_init_recipe(&recipe, FT_RENDER_NEGATIVE);
  CHECK(ft_compile_print(&CLASSIC, &recipe, (ft_tone){0, 0, 0, 0}, pr, &err) ==
        0);
  ft_borrow_print_tables(pr, &t);
  CHECK(t.is_finish == 0 && t.is_black_and_white == 0);
  CHECK(count_output_curve_entries_apart_from_the_square_gpu_js_uses(&t) == 0);

  ft_finish_parameters finish = ft_finish_neutral;
  finish.saturation_factor = 1.1f;
  ft_print_module_finish.set_recipe_paper(&finish, &recipe);
  CHECK(ft_print_module_finish.compile(&finish, &recipe, pr, &err) == 0);
  ft_borrow_print_tables(pr, &t);
  CHECK(t.is_finish == 1);
  CHECK(count_output_curve_entries_apart_from_the_square_gpu_js_uses(&t) == 0);

  ft_init_recipe(&recipe, FT_RENDER_BW);
  CHECK(ft_compile_print(&BW, &recipe, (ft_tone){0, 0, 0, 0}, pr, &err) == 0);
  ft_borrow_print_tables(pr, &t);
  CHECK(t.is_black_and_white == 1);
  CHECK(count_output_curve_entries_apart_from_the_square_gpu_js_uses(&t) == 0);
}

int main(void) {
  pr = ft_new_print_render();
  CHECK(pr != NULL);
  ref = ft_new_render();
  CHECK(ref != NULL);
  ft_init_image(&im);
  ft_init_image(&underexposed);
  ft_init_image(&out1);
  ft_init_image(&out2);
  CHECK(ft_allocate_image(&im, W, H, &e) == 0);
  CHECK(ft_allocate_image(&underexposed, W, H, &e) == 0);
  CHECK(ft_allocate_image(&out1, W, H, &e) == 0);
  CHECK(ft_allocate_image(&out2, W, H, &e) == 0);
  ft_init_image(&flat);
  ft_init_image(&past_floor);
  CHECK(ft_allocate_image(&flat, W, H, &e) == 0);
  CHECK(ft_allocate_image(&past_floor, W, H, &e) == 0);
  fill_flat(&flat, BASE);
  fill_flat(&past_floor, (const float[3]){1, 1, 5});
  fill_noisy_grey_ramp_negative(&im, 1);
  fill_noisy_grey_ramp_negative(&underexposed, 0.1);
  one[0] = &im;
  roll2[0] = &im;
  roll2[1] = &underexposed;

  test_the_classic_chain_is_estimate_recipe_bit_for_bit();
  test_the_classic_slide_chain_is_estimate_recipe_too();
  test_3_clicks_are_0_025_d_and_one_of_each_colour_is_one_density();
  test_36_density_clicks_are_0_3_d_a_stop();
  test_3_colour_clicks_take_2_5_cc_of_their_complement();
  test_on_the_print_cyan_takes_red_out_and_density_darkens();
  test_clicks_beyond_297_and_colour_clicks_on_bw_are_refused();
  test_a_tint_beyond_50_cc_is_clamped_and_reported();
  test_classic_stretches_a_thin_frame_to_its_own_range();
  test_stock_prints_every_frame_at_scale_times_the_roll_median_ratio();
  test_a_fixed_ratio_gives_exactly_scale_times_ratio();
  test_bw_stock_has_a_luminance_base_one_range_and_no_tint();
  test_stock_film_gives_a_slide_roll_no_range();
  test_the_estimate_says_which_ranges_it_measured();
  test_stock_leaves_a_frame_without_highlights_out_of_the_median();
  test_a_range_never_measured_is_refused_not_guessed();
  test_a_roll_needs_at_least_one_frame();
  test_the_stats_proxy_is_512_px_on_the_long_side_never_upscaled();
  test_median_of_odd_and_even_counts();
  test_median_sorts_its_values_in_place();

  test_print_tables_name_the_kind();
  test_output_curve_is_the_clipped_square_gpu_js_recomputes();

  ft_free_image(&im);
  ft_free_image(&underexposed);
  ft_free_image(&out1);
  ft_free_image(&out2);
  ft_free_image(&flat);
  ft_free_image(&past_floor);
  ft_free_render(ref);
  ft_free_print_render(pr);
  return TEST_DONE();
}
