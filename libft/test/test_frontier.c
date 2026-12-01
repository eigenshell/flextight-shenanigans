/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_pm.h"
#include "ft_print.h"
#include "test/ftest.h"

enum { W = 400, H = 100, N = 8 };
static const float ZERO[3] = {0, 0, 0};

static const ft_stock_film_parameters FLAT = {1, 1, {1, 1, 1}};
static const ft_frontier_parameters FP = {0.7, 0.9,       0.6, 0.3,
                                          0.2, {0, 0, 0}, 6};
static const ft_emulsion NEG = {"test-neg",
                                "Test",
                                FT_RENDER_NEGATIVE,
                                &ft_film_module_stock,
                                &FLAT,
                                &ft_balance_module_frontier,
                                &FP,
                                &ft_print_module_classic,
                                NULL,
                                &ft_output_module_classic,
                                NULL,
                                NULL};
static const ft_emulsion BW = {"test-bw",    "Test b&w",
                               FT_RENDER_BW, &ft_film_module_stock,
                               &FLAT,        &ft_balance_module_frontier,
                               &FP,          &ft_print_module_classic,
                               NULL,         &ft_output_module_classic,
                               NULL,         NULL};
static const ft_emulsion SLIDE = {"test-slide",
                                  "Test slide",
                                  FT_RENDER_SLIDE,
                                  &ft_film_module_classic,
                                  NULL,
                                  &ft_balance_module_frontier,
                                  &FP,
                                  &ft_print_module_classic,
                                  NULL,
                                  &ft_output_module_classic,
                                  NULL,
                                  NULL};

static void fill_striped_frame_with_cast(ft_image* im, double mean_density,
                                         const double cast[3],
                                         int saturated_green_below_x) {
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++)
      for(c = 0; c < 3; c++) {
        double d = mean_density +
                   ((x / 8) % 2 ? 0.2 : -0.2) +
                   cast[c] +
                   (x < saturated_green_below_x && c == 1 ? 0.6 : 0);
        im->pixels[3 * (y * W + x) + c] = (float)pow(10, -d);
      }
}

static double lift(const ft_recipe* r, int c) {
  return r->print_exposure_stops * log10(2) + r->filtration_cc[c] / 100.0;
}

static void get_print_exposure_of_frame_mean(const ft_print_frame* fr,
                                             const ft_recipe* r, double e[3]) {
  int c;
  for(c = 0; c < 3; c++)
    e[c] = fr->mean_green_referenced_density_above_base[c] + lift(r, c);
}

static double avg3(const double v[3]) { return (v[0] + v[1] + v[2]) / 3; }

static const double CAST[3] = {0.12, 0, 0};
static const double MEANS[N] = {0.5, 0.6, 0.7, 0.8, 0.9, 1.0, 1.1, 1.2};
static const ft_cmyd NONE = {0, 0, 0, 0};
static ft_image ims[N + 1];
static const ft_image* ptr[N + 1];
static ft_print_frame fr[N + 1];
static ft_print_roll roll;
static ft_recipe r;
static ft_err e;

static void test_a_roll_cast_is_removed_in_full_and_the_roll_prints_at_the_aim(
  void) {
  int i, c;
  CHECK(ft_measure_print_roll(&NEG, ZERO, ptr, N, fr, &roll, &e) == 0);
  CHECK_NEAR(roll.balance_reference_density, (0.8 + 0.9) / 2 + 0.04, 1e-4);
  CHECK_NEAR(roll.balance_reference_colour[0], 0.08, 1e-4);
  CHECK_NEAR(roll.balance_reference_colour[1], -0.04, 1e-4);
  for(i = 0; i < N; i++) {
    double ev[3];
    CHECK_NEAR(fr[i].mean_green_referenced_density_above_base[0],
               MEANS[i] + 0.12, 1e-4);
    CHECK_NEAR(fr[i].mean_green_referenced_density_above_base[1], MEANS[i],
               1e-4);
    CHECK(ft_make_print_recipe(&NEG, &roll, &fr[i], NONE, &r, NULL, NULL, &e) ==
          0);
    get_print_exposure_of_frame_mean(&fr[i], &r, ev);
    for(c = 0; c < 3; c++) CHECK_NEAR(ev[c], avg3(ev), 1e-4);
    double density_share = 0.9;
    CHECK_NEAR(avg3(ev),
               0.7 + (1 - density_share) *
                       (avg3(fr[i].mean_green_referenced_density_above_base) -
                        roll.balance_reference_density),
               1e-4);
  }
}

static void test_a_frames_own_cast_is_corrected_by_the_colour_share_only(void) {
  static const double BLUE[3] = {0.12, 0, 0.1};
  double ev[3], dev[3], m;
  int c;
  fill_striped_frame_with_cast(&ims[N], 0.8, BLUE, 0);
  CHECK(ft_measure_print_roll(&NEG, ZERO, ptr, N + 1, fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&NEG, &roll, &fr[N], NONE, &r, NULL, NULL, &e) ==
        0);
  get_print_exposure_of_frame_mean(&fr[N], &r, ev);
  m = avg3(fr[N].mean_green_referenced_density_above_base);
  for(c = 0; c < 3; c++)
    dev[c] = (fr[N].mean_green_referenced_density_above_base[c] - m) -
             roll.balance_reference_colour[c];
  for(c = 0; c < 3; c++)
    CHECK_NEAR(ev[c] - avg3(ev), (1 - 0.6) * (dev[c] - avg3(dev)), 1e-4);
  CHECK(ev[2] > avg3(ev) + 0.02);
}

static void test_a_cast_beyond_the_clamp_is_scaled_down_as_a_whole(void) {
  static const double BIG[3] = {0.12, 0, 1.2};
  ft_print_auto a0, a1;
  fill_striped_frame_with_cast(&ims[N], 0.8, BIG, 0);
  CHECK(ft_measure_print_roll(&NEG, ZERO, ptr, N + 1, fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&NEG, &roll, &fr[0], NONE, &r, &a0, NULL, &e) ==
        0);
  CHECK(ft_make_print_recipe(&NEG, &roll, &fr[N], NONE, &r, &a1, NULL, &e) ==
        0);
  double colour_share = 0.6;
  double clamp_density = 0.3;
  double blue_deviation = 0.8;
  double red_and_green_deviation = -0.4;
  double scale_down = clamp_density / (colour_share * blue_deviation);
  CHECK_NEAR(a1.tint_cc[2] - a0.tint_cc[2],
             -100 * colour_share * blue_deviation * scale_down, 0.01);
  CHECK_NEAR(a1.tint_cc[0] - a0.tint_cc[0],
             -100 * colour_share * red_and_green_deviation * scale_down, 0.01);
  CHECK_NEAR(a1.tint_cc[1] - a0.tint_cc[1],
             -100 * colour_share * red_and_green_deviation * scale_down, 0.01);
}

static void test_a_saturated_subject_is_left_out_of_the_means(void) {
  ft_print_auto a0, a1;
  int c;
  fill_striped_frame_with_cast(&ims[N], 0.8, CAST, 320);
  CHECK(ft_measure_print_roll(&NEG, ZERO, ptr, N + 1, fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&NEG, &roll, &fr[0], NONE, &r, &a0, NULL, &e) ==
        0);
  CHECK(ft_make_print_recipe(&NEG, &roll, &fr[N], NONE, &r, &a1, NULL, &e) ==
        0);
  for(c = 0; c < 3; c++) CHECK_NEAR(a1.tint_cc[c], a0.tint_cc[c], 1.0);
  CHECK(fabs(a1.tint_cc[1] - a0.tint_cc[1]) < 3);
}

static void test_a_short_roll_takes_the_colour_aim_not_the_roll_median(void) {
  double ev[3], ch[3];
  int c;
  CHECK(ft_measure_print_roll(&NEG, ZERO, ptr, 3, fr, &roll, &e) == 0);
  for(c = 0; c < 3; c++) CHECK(roll.balance_reference_colour[c] == 0);
  CHECK(ft_make_print_recipe(&NEG, &roll, &fr[1], NONE, &r, NULL, NULL, &e) ==
        0);
  get_print_exposure_of_frame_mean(&fr[1], &r, ev);
  for(c = 0; c < 3; c++)
    ch[c] = fr[1].mean_green_referenced_density_above_base[c] -
            avg3(fr[1].mean_green_referenced_density_above_base);
  for(c = 0; c < 3; c++) CHECK_NEAR(ev[c] - avg3(ev), (1 - 0.6) * ch[c], 1e-4);
}

static void test_bw_balance_sets_density_only(void) {
  ft_print_auto a;
  double m;
  CHECK(ft_measure_print_roll(&BW, ZERO, ptr, N, fr, &roll, &e) == 0);
  CHECK(ft_make_print_recipe(&BW, &roll, &fr[2], NONE, &r, &a, NULL, &e) == 0);
  CHECK(a.tint_cc[0] == 0 && a.tint_cc[1] == 0 && a.tint_cc[2] == 0);
  m = fr[2].mean_green_referenced_density_above_base[1];
  CHECK_NEAR(r.print_exposure_stops * log10(2),
             0.7 -
               roll.balance_reference_density +
               0.9 * (roll.balance_reference_density - m),
             1e-5);
}

static void test_frontier_refuses_slides_and_frames_without_film(void) {
  ft_recipe rr;
  size_t k;
  CHECK(ft_measure_print_roll(&SLIDE, ZERO, ptr, 1, fr, &roll, &e) == -1);
  CHECK(strcmp(e.message, "frontier: colour negatives and b&w only") == 0);
  for(k = 0; k < (size_t)W * H * 3; k++) ims[N].pixels[k] = 1;
  ft_init_recipe(&rr, FT_RENDER_NEGATIVE);
  CHECK(ft_balance_module_frontier.measure_frame_means(&FP, &rr, &ims[N],
                                                       &fr[0], &e) == -1);
  CHECK(strcmp(e.message, "frontier: no film pixels to measure") == 0);
}

int main(void) {
  int i;
  for(i = 0; i <= N; i++) {
    ft_init_image(&ims[i]);
    CHECK(ft_allocate_image(&ims[i], W, H, &e) == 0);
    ptr[i] = &ims[i];
  }
  for(i = 0; i < N; i++) {
    fill_striped_frame_with_cast(&ims[i], MEANS[i], CAST, 0);
  }
  test_a_roll_cast_is_removed_in_full_and_the_roll_prints_at_the_aim();
  test_a_frames_own_cast_is_corrected_by_the_colour_share_only();
  test_a_cast_beyond_the_clamp_is_scaled_down_as_a_whole();
  test_a_saturated_subject_is_left_out_of_the_means();
  test_a_short_roll_takes_the_colour_aim_not_the_roll_median();
  test_bw_balance_sets_density_only();
  test_frontier_refuses_slides_and_frames_without_film();
  for(i = 0; i <= N; i++) ft_free_image(&ims[i]);
  return TEST_DONE();
}
