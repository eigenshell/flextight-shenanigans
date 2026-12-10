/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_render.h"
#include "ft_render_auto.h"
#include "test/ftest.h"

static ft_render* cr;
static ft_range_status range_status[3];

static uint32_t rng = 99;
static double urand(void) {
  rng = rng * 1664525u + 1013904223u;
  return ((rng >> 8) + 0.5) / 16777216.0;
}
static double gauss(void) {
  return sqrt(-2 * log(urand())) * cos(6.283185307179586 * urand());
}

#define DARK_NOISE_TRANSMITTANCE 0.0005
#define OPEN_BEAM_DN 6000

static float read_noisy_holder_metal_pixel(void) {
  double t = 0.001 + 0.0005 * gauss();
  return (float)(t > 0 ? t : 0);
}

static void rec2020_to_cielab_d65(const double rgb[3], double out[3]) {
  static const double M[9] = {0.6369580, 0.1446169, 0.1688810,
                              0.2627002, 0.6779981, 0.0593017,
                              0.0000000, 0.0280727, 1.0609851};
  static const double W[3] = {0.95047, 1.0, 1.08883};
  double f[3];
  int i;
  for(i = 0; i < 3; i++) {
    double v =
      (M[3 * i] * rgb[0] + M[3 * i + 1] * rgb[1] + M[3 * i + 2] * rgb[2]) /
      W[i];
    f[i] = v > 216.0 / 24389 ? cbrt(v) : (24389.0 / 27 * v + 16) / 116;
  }
  out[0] = 116 * f[1] - 16;
  out[1] = 500 * (f[0] - f[1]);
  out[2] = 200 * (f[1] - f[2]);
}

enum { W = 960, H = 200, STEPS = 12 };
static const float ORANGE_MASK_DENSITY[3] = {0.25f, 0.6f, 0.9f};
static const double DYE_LAYER_GAMMA[3] = {0.55, 0.62, 0.70};

static double get_scanner_noise_sigma(double t) {
  return sqrt(DARK_NOISE_TRANSMITTANCE * DARK_NOISE_TRANSMITTANCE +
              t / OPEN_BEAM_DN);
}

static void fill_negative_of_grey_ramp_and_colour_patches(ft_image* im,
                                                          double scale) {
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++) {
      double ex[3];
      if(x < W * 7 / 10) {
        int s = x * STEPS / (W * 7 / 10);
        ex[0] = ex[1] = ex[2] = scale * pow(10, -2 + 2.0 * s / (STEPS - 1));
      } else {
        int p = y * 3 / H;
        ex[0] = scale * (p == 0 ? 0.6 : 0.05);
        ex[1] = scale * (p == 1 ? 0.6 : 0.05);
        ex[2] = scale * (p == 2 ? 0.6 : 0.05);
      }
      for(c = 0; c < 3; c++) {
        double d =
          ORANGE_MASK_DENSITY[c] + DYE_LAYER_GAMMA[c] * log10(ex[c] / 0.002);
        double t = pow(10, -d), sig = get_scanner_noise_sigma(t);
        im->pixels[3 * (y * W + x) + c] = (float)(t + sig * gauss());
      }
    }
}

static void negative(ft_image* im) {
  fill_negative_of_grey_ramp_and_colour_patches(im, 1.0);
}

static void get_grey_step_mean(const ft_image* im, int s, double out[3]) {
  int x0 = s * (W * 7 / 10) / STEPS + 3;
  int x1 = (s + 1) * (W * 7 / 10) / STEPS - 3;
  int x, y, c, n = 0;
  out[0] = out[1] = out[2] = 0;
  for(y = 10; y < H - 10; y++)
    for(x = x0; x < x1; x++, n++)
      for(c = 0; c < 3; c++) out[c] += im->pixels[3 * (y * W + x) + c];
  for(c = 0; c < 3; c++) out[c] /= n;
}

static void fill_unexposed_strip_on_the_left(ft_image* image) {
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W / 50 + 8; x++)
      for(c = 0; c < 3; c++)
        image->pixels[3 * (y * W + x) + c] =
          (float)pow(10, -ORANGE_MASK_DENSITY[c]);
}

static const ft_image* one[1];
static ft_image im;
static ft_recipe r;
static ft_err e;

static void test_auto_resets_tint_and_ranges_follow_the_dye_gammas(void) {
  int c;
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&r, ORANGE_MASK_DENSITY);
  r.filtration_cc[0] = 7;
  CHECK(ft_estimate_recipe(one, 1, &r, range_status, &e) == 0);
  CHECK(r.filtration_cc[0] == 0);
  for(c = 0; c < 3; c++)
    CHECK_NEAR(r.highlight_above_base_density[c],
               DYE_LAYER_GAMMA[c] * log10(1 / 0.002), 0.06);
  CHECK(r.print_exposure_stops > 0 && r.print_exposure_stops < 6);
}

static void test_auto_exposure_puts_the_highlight_0_03_d_off_paper_white(void) {
  double share_of_default_paper = 0.03 / 2.0;
  double steepness_at_grade_1_5 = 4 * 1.5;
  CHECK_NEAR(r.print_exposure_stops,
             -(log(share_of_default_paper / (1 - share_of_default_paper)) /
                 steepness_at_grade_1_5 +
               0.5) *
               r.highlight_above_base_density[1] /
               log10(2),
             1e-5);
}

static void test_auto_exposure_alone_matches_bit_for_bit_and_follows_grade(
  void) {
  CHECK(ft_estimate_auto_exposure(&r) == r.print_exposure_stops);
  ft_recipe g = r;
  g.paper_grade = 3;
  CHECK_NEAR(ft_estimate_auto_exposure(&g),
             -(log(0.015 / 0.985) / 12 + 0.5) *
               r.highlight_above_base_density[1] /
               log10(2),
             1e-5);
  g.paper_grade = 0;
  CHECK(ft_estimate_auto_exposure(&g) == 0);
}

static void test_the_rendered_grey_steps_are_neutral_rising_and_reach_white(
  void) {
  int s;
  CHECK(ft_compile_render(&r, cr, &e) == 0);
  ft_apply_render(cr, im.pixels, im.pixels, (size_t)im.width * im.height);
  double prev = -1;
  for(s = 0; s < STEPS; s++) {
    double m[3], l[3];
    get_grey_step_mean(&im, s, m);
    rec2020_to_cielab_d65(m, l);
    CHECK(fabs(l[1]) < 1 && fabs(l[2]) < 1);
    CHECK(l[0] > prev);
    prev = l[0];
  }
  CHECK(prev > 90);
}

static void test_the_base_comes_from_an_unexposed_strip_in_the_frame(void) {
  float d[3];
  int c;
  negative(&im);
  fill_unexposed_strip_on_the_left(&im);
  CHECK(ft_estimate_base_from_frames(one, 1, FT_RENDER_NEGATIVE, d, &e) == 0);
  for(c = 0; c < 3; c++) CHECK_NEAR(d[c], ORANGE_MASK_DENSITY[c], 0.002);
}

static void test_a_slide_base_is_the_densest_film(void) {
  int i;
  float d[3];
  int black_rows = 20;
  for(i = 0; i < W * H * 3; i++) im.pixels[i] = 0.3f;
  for(i = 0; i < W * black_rows * 3; i++) im.pixels[W * 3 * 90 + i] = 0.001f;
  CHECK(ft_estimate_base_from_frames(one, 1, FT_RENDER_SLIDE, d, &e) == 0);
  CHECK_NEAR(d[0], 3.0, 0.002);
}

static void test_opaque_metal_at_the_floor_is_not_the_slide_black(void) {
  int i;
  float d[3];
  for(i = 0; i < H; i++)
    memset(im.pixels + 3 * (i * W + 21), 0, 40 * 3 * sizeof(float));
  CHECK(ft_estimate_base_from_frames(one, 1, FT_RENDER_SLIDE, d, &e) == 0);
  CHECK_NEAR(d[0], 3.0, 0.002);
}

static void test_auto_leaves_a_slide_exposure_at_0(void) {
  ft_init_recipe(&r, FT_RENDER_SLIDE);
  r.print_exposure_stops = 2;
  CHECK(ft_estimate_recipe(one, 1, &r, range_status, &e) == 0 &&
        r.print_exposure_stops == 0);
}

static void test_bw_has_one_luminance_range_above_the_folded_base(void) {
  int c;
  negative(&im);
  ft_init_recipe(&r, FT_RENDER_BW);
  ft_set_recipe_base(&r, ORANGE_MASK_DENSITY);
  CHECK(ft_estimate_recipe(one, 1, &r, range_status, &e) == 0);
  CHECK(r.highlight_above_base_density[0] ==
          r.highlight_above_base_density[1] &&
        r.highlight_above_base_density[1] == r.highlight_above_base_density[2]);
  double white_step_luminance = 0;
  for(c = 0; c < 3; c++)
    white_step_luminance += r.bw_luminance_weights[c] *
                            pow(10, -(ORANGE_MASK_DENSITY[c] +
                                      DYE_LAYER_GAMMA[c] * log10(1 / 0.002)));
  CHECK_NEAR(r.highlight_above_base_density[1],
             -log10(white_step_luminance) - r.base_or_slide_black_density[0],
             0.06);
}

static void test_the_same_frame_twice_pools_to_the_same_range(void) {
  const ft_image* two[2];
  ft_recipe a = r;
  two[0] = two[1] = &im;
  CHECK(ft_estimate_recipe(two, 2, &a, range_status, &e) == 0);
  CHECK_NEAR(a.highlight_above_base_density[1],
             r.highlight_above_base_density[1], 0.005);
}

static void test_noisy_holder_metal_off_the_block_grid_is_not_the_highlight(
  void) {
  ft_image mt;
  const ft_image* mp[1];
  ft_recipe t;
  int x, y, c;
  int metal_from_x = 102;
  ft_init_image(&mt);
  CHECK(ft_allocate_image(&mt, 200, 100, &e) == 0);
  for(y = 0; y < 100; y++)
    for(x = 0; x < 200; x++)
      for(c = 0; c < 3; c++)
        mt.pixels[3 * (y * 200 + x) + c] =
          x >= metal_from_x ? read_noisy_holder_metal_pixel()
                            : (float)pow(10, -(ORANGE_MASK_DENSITY[c] + 1.0));
  mp[0] = &mt;
  ft_init_recipe(&t, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&t, ORANGE_MASK_DENSITY);
  CHECK(ft_estimate_recipe(mp, 1, &t, range_status, &e) == 0);
  for(c = 0; c < 3; c++)
    CHECK_NEAR(t.highlight_above_base_density[c], 1.0, 0.01);
  ft_free_image(&mt);
}

static void
test_a_thin_highlight_without_a_same_area_neighbour_uses_the_percentile(void) {
  ft_image st;
  const ft_image* sp[1];
  ft_recipe t;
  int x, y, c;
  ft_init_image(&st);
  CHECK(ft_allocate_image(&st, 200, 100, &e) == 0);
  for(y = 0; y < 100; y++)
    for(x = 0; x < 200; x++)
      for(c = 0; c < 3; c++)
        st.pixels[3 * (y * 200 + x) + c] = (float)pow(
          10, -(ORANGE_MASK_DENSITY[c] + (x >= 100 && x < 104 ? 2.0 : 1.0)));
  sp[0] = &st;
  ft_init_recipe(&t, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&t, ORANGE_MASK_DENSITY);
  CHECK(ft_estimate_recipe(sp, 1, &t, range_status, &e) == 0);
  for(c = 0; c < 3; c++)
    CHECK_NEAR(t.highlight_above_base_density[c], 2.0, 0.01);
  ft_free_image(&st);
}

static void
test_pooled_frames_take_the_brightest_highlight_and_empty_frames_add_nothing(
  void) {
  ft_image dim, without_pixels;
  const ft_image *pair[2], *with_empty[2], *dp[1];
  ft_recipe ra, rb, rp, rn;
  int c;
  negative(&im);
  ft_init_image(&dim);
  CHECK(ft_allocate_image(&dim, W, H, &e) == 0);
  fill_negative_of_grey_ramp_and_colour_patches(&dim, 0.1);
  ft_init_image(&without_pixels);
  without_pixels.width = W;
  without_pixels.height = H;
  ft_init_recipe(&ra, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&ra, ORANGE_MASK_DENSITY);
  rb = rp = rn = ra;
  pair[0] = &im;
  pair[1] = &dim;
  with_empty[0] = &im;
  with_empty[1] = &without_pixels;
  dp[0] = &dim;
  CHECK(ft_estimate_recipe(dp, 1, &rb, range_status, &e) == 0);
  CHECK(ft_estimate_recipe(one, 1, &ra, range_status, &e) == 0);
  CHECK(ft_estimate_recipe(pair, 2, &rp, range_status, &e) == 0);
  CHECK(ft_estimate_recipe(with_empty, 2, &rn, range_status, &e) == 0);
  for(c = 0; c < 3; c++) {
    CHECK(rb.highlight_above_base_density[c] <
          ra.highlight_above_base_density[c] - 0.3);
    CHECK_NEAR(rp.highlight_above_base_density[c],
               ra.highlight_above_base_density[c], 0.02);
    CHECK(rn.highlight_above_base_density[c] ==
          ra.highlight_above_base_density[c]);
  }
  CHECK(rn.print_exposure_stops == ra.print_exposure_stops);
  ft_free_image(&dim);
}

static void test_a_noisy_holder_band_does_not_drive_the_range(void) {
  int x, y, c;
  int band_width = 62;
  negative(&im);
  for(y = 0; y < H; y++)
    for(x = 0; x < band_width; x++)
      for(c = 0; c < 3; c++)
        im.pixels[3 * (y * W + x) + c] = read_noisy_holder_metal_pixel();
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&r, ORANGE_MASK_DENSITY);
  CHECK(ft_estimate_recipe(one, 1, &r, range_status, &e) == 0);
  for(c = 0; c < 3; c++)
    CHECK_NEAR(r.highlight_above_base_density[c],
               DYE_LAYER_GAMMA[c] * log10(1 / 0.002), 0.06);
  CHECK(ft_compile_render(&r, cr, &e) == 0);
}

static void test_a_clear_band_off_the_block_grid_is_not_the_thinnest_film(
  void) {
  float d[3];
  int x, y, c;
  float open_beam_transmittance = 1.02f;
  negative(&im);
  fill_unexposed_strip_on_the_left(&im);
  for(y = 0; y < H; y++)
    for(x = 805; x < 862; x++)
      for(c = 0; c < 3; c++)
        im.pixels[3 * (y * W + x) + c] = open_beam_transmittance;
  CHECK(ft_estimate_base_from_frames(one, 1, FT_RENDER_NEGATIVE, d, &e) == 0);
  for(c = 0; c < 3; c++) {
    CHECK_NEAR(d[c], ORANGE_MASK_DENSITY[c], 0.002);
    CHECK(d[c] >= 0);
  }
}

static void test_thin_paper_and_grade_0_give_a_finite_exposure(void) {
  negative(&im);
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&r, ORANGE_MASK_DENSITY);
  r.paper_black_density = 0.02f;
  r.paper_white_density = 0;
  CHECK(ft_estimate_recipe(one, 1, &r, range_status, &e) == 0);
  CHECK(isfinite(r.print_exposure_stops) &&
        r.print_exposure_stops >= -6 &&
        r.print_exposure_stops <= 6);
  ft_init_recipe(&r, FT_RENDER_NEGATIVE);
  ft_set_recipe_base(&r, ORANGE_MASK_DENSITY);
  r.paper_grade = 0;
  CHECK(ft_estimate_recipe(one, 1, &r, range_status, &e) == 0 &&
        r.print_exposure_stops == 0);
}

static void test_a_dense_2_55_d_bw_highlight_is_not_taken_for_metal(void) {
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++) {
      double t = x >= 400 && x < 515 ? pow(10, -2.55) : 0.1;
      double sig = get_scanner_noise_sigma(t);
      for(c = 0; c < 3; c++)
        im.pixels[3 * (y * W + x) + c] = (float)(t + sig * gauss());
    }
  ft_init_recipe(&r, FT_RENDER_BW);
  r.base_or_slide_black_density[0] = r.base_or_slide_black_density[1] =
    r.base_or_slide_black_density[2] = 0.2f;
  CHECK(ft_estimate_recipe(one, 1, &r, range_status, &e) == 0);
  CHECK_NEAR(r.highlight_above_base_density[1], 2.55 - 0.2, 0.06);
}

static void test_a_noisy_3_5_d_slide_black_is_found(void) {
  float d[3];
  int x, y, c;
  for(y = 0; y < H; y++)
    for(x = 0; x < W; x++)
      for(c = 0; c < 3; c++)
        im.pixels[3 * (y * W + x) + c] =
          y >= 92 && y < 108 ? (float)(pow(10, -3.5) + 4e-5 * gauss()) : 0.3f;
  CHECK(ft_estimate_base_from_frames(one, 1, FT_RENDER_SLIDE, d, &e) == 0);
  for(c = 0; c < 3; c++) CHECK_NEAR(d[c], 3.5, 0.05);
}

static void test_a_band_of_infinite_red_does_not_move_the_red_base(void) {
  float d[3];
  int x, y, c;
  negative(&im);
  fill_unexposed_strip_on_the_left(&im);
  for(y = 0; y < H; y++)
    for(x = 100; x < 160; x++) im.pixels[3 * (y * W + x)] = INFINITY;
  CHECK(ft_estimate_base_from_frames(one, 1, FT_RENDER_NEGATIVE, d, &e) == 0);
  for(c = 0; c < 3; c++) CHECK_NEAR(d[c], ORANGE_MASK_DENSITY[c], 0.002);
}

static void
test_metal_with_resize_ringing_is_never_the_highlight_for_any_noise_seed(void) {
  static const float RESIZE_RINGING[3] = {-0.004f, 0.008f, 0.003f};
  double metal_transmittance_on_a_preview = 0.0018;
  ft_image nm;
  const ft_image* np[1];
  int seed, x, y, c;
  ft_init_image(&nm);
  CHECK(ft_allocate_image(&nm, 160, 120, &e) == 0);
  np[0] = &nm;
  for(seed = 0; seed < 8; seed++) {
    ft_recipe t;
    rng = 1000u + (uint32_t)seed;
    for(y = 0; y < 120; y++)
      for(x = 0; x < 160; x++)
        for(c = 0; c < 3; c++) {
          int highlight = x >= 20 && x < 60 && y >= 20 && y < 100;
          double t0 =
            pow(10, -(ORANGE_MASK_DENSITY[c] + (highlight ? 1.8 : 1.0)));
          if(x >= 130) {
            t0 = x < 133 ? RESIZE_RINGING[x - 130]
                         : metal_transmittance_on_a_preview;
          }
          nm.pixels[3 * (y * 160 + x) + c] = (float)(t0 + 0.0002 * gauss());
        }
    ft_init_recipe(&t, FT_RENDER_NEGATIVE);
    ft_set_recipe_base(&t, ORANGE_MASK_DENSITY);
    CHECK(ft_estimate_recipe(np, 1, &t, range_status, &e) == 0);
    for(c = 0; c < 3; c++)
      CHECK_NEAR(t.highlight_above_base_density[c], 1.8, 0.02);
  }
  ft_free_image(&nm);
}

static void test_no_pixels_is_an_error_saying_so_not_a_crash(void) {
  ft_image empty;
  const ft_image* z[1];
  float d[3];
  ft_init_image(&empty);
  z[0] = &empty;
  CHECK(ft_estimate_base_from_frames(z, 1, FT_RENDER_NEGATIVE, d, &e) == -1);
  CHECK(strcmp(e.message, "auto: no pixels for a film base estimate") == 0);
  CHECK(ft_estimate_recipe(z, 1, &r, range_status, &e) == -1);
  CHECK(strcmp(e.message, "auto: no pixels to estimate from") == 0);
}

int main(void) {
  cr = ft_new_render();
  CHECK(cr != NULL);
  ft_init_image(&im);
  CHECK(ft_allocate_image(&im, W, H, &e) == 0);
  negative(&im);
  one[0] = &im;

  test_auto_resets_tint_and_ranges_follow_the_dye_gammas();
  test_auto_exposure_puts_the_highlight_0_03_d_off_paper_white();
  test_auto_exposure_alone_matches_bit_for_bit_and_follows_grade();
  test_the_rendered_grey_steps_are_neutral_rising_and_reach_white();
  test_the_base_comes_from_an_unexposed_strip_in_the_frame();
  test_a_slide_base_is_the_densest_film();
  test_opaque_metal_at_the_floor_is_not_the_slide_black();
  test_auto_leaves_a_slide_exposure_at_0();
  test_bw_has_one_luminance_range_above_the_folded_base();
  test_the_same_frame_twice_pools_to_the_same_range();
  test_noisy_holder_metal_off_the_block_grid_is_not_the_highlight();
  test_a_thin_highlight_without_a_same_area_neighbour_uses_the_percentile();
  test_pooled_frames_take_the_brightest_highlight_and_empty_frames_add_nothing();
  test_a_noisy_holder_band_does_not_drive_the_range();
  test_a_clear_band_off_the_block_grid_is_not_the_thinnest_film();
  test_thin_paper_and_grade_0_give_a_finite_exposure();
  test_a_dense_2_55_d_bw_highlight_is_not_taken_for_metal();
  test_a_noisy_3_5_d_slide_black_is_found();
  test_a_band_of_infinite_red_does_not_move_the_red_base();
  test_metal_with_resize_ringing_is_never_the_highlight_for_any_noise_seed();
  test_no_pixels_is_an_error_saying_so_not_a_crash();
  ft_free_image(&im);
  ft_free_render(cr);
  return TEST_DONE();
}
