/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_pm.h"
#include "ft_print_private.h"
#include "test/ftest.h"

static ft_print_render* classic;
static ft_print_render* finished;
static ft_err error;

static const float BASE[3] = {0.3f, 0.6f, 0.85f};
static const float RANGE[3] = {0.9f, 1.0f, 1.1f};

static ft_recipe make_recipe(ft_render_mode mode) {
  ft_recipe recipe;
  ft_init_recipe(&recipe, mode);
  memcpy(recipe.base_or_slide_black_density, BASE,
         sizeof recipe.base_or_slide_black_density);
  memcpy(recipe.highlight_above_base_density, RANGE,
         sizeof recipe.highlight_above_base_density);
  return recipe;
}

static void get_oklab_chroma_and_hue_degrees(const double rgb[3],
                                             double* chroma, double* hue) {
  static const double REC2020_TO_LMS[9] = {
    0.6166884418, 0.3601590705, 0.0230432935, 0.2651401962, 0.6358564847,
    0.0990302336, 0.1001506451, 0.2040043234, 0.6963246774};
  static const double LMS_TO_LAB[9] = {
    0.2104542553, 0.7936177850, -0.0040720468, 1.9779984951, -2.4285922050,
    0.4505937099, 0.0259040371, 0.7827717662,  -0.8086757660};
  double lms[3];
  double lab[3];
  for(uint32_t r = 0; r < 3; r++) {
    lms[r] = cbrt(REC2020_TO_LMS[3 * r] * rgb[0] +
                  REC2020_TO_LMS[3 * r + 1] * rgb[1] +
                  REC2020_TO_LMS[3 * r + 2] * rgb[2]);
  }
  for(uint32_t r = 0; r < 3; r++) {
    lab[r] = LMS_TO_LAB[3 * r] * lms[0] +
             LMS_TO_LAB[3 * r + 1] * lms[1] +
             LMS_TO_LAB[3 * r + 2] * lms[2];
  }
  *chroma = hypot(lab[1], lab[2]);
  *hue = atan2(lab[2], lab[1]) * 180 / 3.14159265358979323846;
}

static void test_a_neutral_finish_prints_exactly_as_the_classic_paper(void) {
  for(int32_t mode = FT_RENDER_NEGATIVE; mode <= FT_RENDER_BW; mode++) {
    if(mode == FT_RENDER_SLIDE) continue;
    ft_recipe recipe = make_recipe((ft_render_mode)mode);
    CHECK(ft_compile_render(&recipe, &classic->compiled.render, &error) == 0);
    classic->kind = FT_PRINT_KIND_RENDER;
    CHECK(ft_print_module_finish.compile(&ft_finish_neutral, &recipe, finished,
                                         &error) == 0);
    CHECK(finished->kind == FT_PRINT_KIND_FINISH);
    CHECK(finished->compiled.finish.has_colour_stage == false);
    for(uint32_t step = 0; step <= 40; step++) {
      float t = powf(10, -2.5f * (float)step / 40);
      float in[3] = {t, t * 0.8f, t * 0.6f};
      float a[3];
      float b[3];
      ft_apply_print(classic, in, a, 1);
      ft_apply_print(finished, in, b, 1);
      for(uint32_t k = 0; k < 3; k++) CHECK_NEAR(b[k], a[k], 1e-6);
    }
  }
}

static void test_a_neutral_colour_stage_gives_the_colour_back(void) {
  double in[3] = {0.4, 0.2, 0.05};
  double out[3];
  ft_apply_finish_colour(&ft_finish_neutral, FT_RENDER_NEGATIVE, in, out);
  for(uint32_t k = 0; k < 3; k++) CHECK_NEAR(out[k], in[k], 1e-7);
}

static void test_saturation_scales_chroma_and_keeps_hue(void) {
  ft_finish_parameters finish = ft_finish_neutral;
  finish.saturation_factor = 1.3f;
  double in[3] = {0.30, 0.18, 0.10};
  double out[3];
  double c0, h0, c1, h1;
  ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, in, out);
  get_oklab_chroma_and_hue_degrees(in, &c0, &h0);
  get_oklab_chroma_and_hue_degrees(out, &c1, &h1);
  CHECK_NEAR(c1 / c0, 1.3, 1e-5);
  CHECK_NEAR(h1, h0, 1e-4);
}

static void test_a_band_turns_hue_near_its_centre_and_leaves_far_hues_alone(
  void) {
  ft_finish_parameters finish = ft_finish_neutral;
  finish.bands[FT_FINISH_BAND_GREEN].hue_turn_degrees = -8;
  finish.bands[FT_FINISH_BAND_GREEN].chroma_factor = 1.2f;
  double green[3] = {0.08, 0.30, 0.06};
  double blue[3] = {0.05, 0.08, 0.40};
  double out[3];
  double c0, h0, c1, h1;
  get_oklab_chroma_and_hue_degrees(green, &c0, &h0);
  ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, green, out);
  get_oklab_chroma_and_hue_degrees(out, &c1, &h1);
  CHECK(h0 > 125 && h0 < 155);
  CHECK(h1 < h0 - 6 && h1 > h0 - 8.01);
  CHECK(c1 / c0 > 1.15 && c1 / c0 < 1.2001);
  get_oklab_chroma_and_hue_degrees(blue, &c0, &h0);
  ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, blue, out);
  get_oklab_chroma_and_hue_degrees(out, &c1, &h1);
  CHECK_NEAR(h1, h0, 0.01);
  CHECK_NEAR(c1 / c0, 1, 1e-3);
}

static ft_finish_parameters make_coloured_finish(void) {
  ft_finish_parameters finish = ft_finish_neutral;
  finish.contrast_factor = 1.15f;
  finish.channel_contrast_factor[2] = 0.95f;
  finish.shadow_hardness_factor = 1.2f;
  finish.highlight_hardness_factor = 0.8f;
  finish.saturation_factor = 1.1f;
  finish.bands[0].chroma_factor = 1.3f;
  finish.bands[5].hue_turn_degrees = 5;
  finish.shadow_tint = (ft_finish_tint){210, 0.01f};
  finish.highlight_tint = (ft_finish_tint){80, 0.01f};
  return finish;
}

static void compile_coloured_finish(const ft_finish_parameters* finish) {
  ft_recipe recipe = make_recipe(FT_RENDER_NEGATIVE);
  ft_print_module_finish.set_recipe_paper(finish, &recipe);
  CHECK(ft_print_module_finish.compile(finish, &recipe, finished, &error) == 0);
  CHECK(finished->compiled.finish.has_colour_stage == true);
}

static void get_fixed_walk_colour(uint32_t step, double rgb[3]) {
  rgb[0] = fmod(step * 0.6180339887, 1);
  rgb[1] = fmod(step * 0.4142135623, 1);
  rgb[2] = fmod(step * 0.7320508075, 1);
}

static void test_the_cube_follows_the_direct_colour_stage(void) {
  ft_finish_parameters finish = make_coloured_finish();
  compile_coloured_finish(&finish);
  double worst = 0;
  for(uint32_t i = 0; i < 2000; i++) {
    double rgb[3];
    get_fixed_walk_colour(i, rgb);
    float in[3];
    float compiled[3];
    double direct[3];
    for(uint32_t k = 0; k < 3; k++) {
      rgb[k] = rgb[k] * rgb[k] * 0.9;
      in[k] = (float)rgb[k];
    }
    float position[3];
    for(uint32_t k = 0; k < 3; k++) {
      position[k] = sqrtf(in[k]) * (FT_FINISH_CUBE_NODES_PER_AXIS - 1);
    }
    ft_interpolate_cube_tetrahedral(&finished->compiled.finish.cube, position,
                                    compiled);
    ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, rgb, direct);
    for(uint32_t k = 0; k < 3; k++) {
      double difference = fabs(compiled[k] - direct[k]);
      if(difference > worst) worst = difference;
    }
  }
  CHECK(worst < 4e-3);
}

static void test_a_coloured_finish_never_leaves_0_to_1_or_turns_nan(void) {
  float extremes[] = {0, 1e-6f, 0.5f, 1.0f, 1.26f, 2.0f, NAN, -1.0f, INFINITY};
  for(uint32_t i = 0; i < sizeof extremes / sizeof extremes[0]; i++) {
    float in[3] = {extremes[i], 0.3f, extremes[i]};
    float out[3];
    ft_apply_print(finished, in, out, 1);
    for(uint32_t k = 0; k < 3; k++) CHECK(out[k] >= 0 && out[k] <= 1);
  }
}

static void test_apply_print_in_place_equals_out_of_place(void) {
  float in[6] = {0.4f, 0.2f, 0.05f, 0.01f, 0.3f, 0.9f};
  float out[6];
  ft_apply_print(finished, in, out, 2);
  ft_apply_print(finished, in, in, 2);
  CHECK(memcmp(in, out, sizeof out) == 0);
}

static void test_bw_stays_grey_and_a_warm_paper_tone_adds_red(void) {
  ft_finish_parameters finish = ft_finish_neutral;
  double grey[3] = {0.05, 0.05, 0.05};
  double out[3];
  ft_apply_finish_colour(&finish, FT_RENDER_BW, grey, out);
  CHECK_NEAR(out[0], out[2], 1e-6);
  finish.bw_paper_tone = (ft_finish_tint){70, 0.03f};
  ft_apply_finish_colour(&finish, FT_RENDER_BW, grey, out);
  CHECK(out[0] > out[2] * 1.05);
}

static void test_bw_without_paper_tone_stays_grey_to_rounding(void) {
  double grey[3] = {0.21, 0.21, 0.21};
  double out[3];
  ft_apply_finish_colour(&ft_finish_neutral, FT_RENDER_BW, grey, out);
  for(uint32_t k = 0; k < 3; k++) CHECK_NEAR(out[k], grey[k], 1e-15);
}

static double get_red_over_blue(const ft_finish_parameters* finish,
                                double grey) {
  double in[3] = {grey, grey, grey};
  double out[3];
  ft_apply_finish_colour(finish, FT_RENDER_BW, in, out);
  return out[0] / out[2];
}

static void test_bw_paper_tone_is_strongest_in_the_shadows(void) {
  ft_finish_parameters finish = ft_finish_neutral;
  finish.bw_paper_tone = (ft_finish_tint){70, 0.03f};
  CHECK(get_red_over_blue(&finish, 0.02) > get_red_over_blue(&finish, 0.5));
}

static void test_a_positive_cast_prints_that_channel_lighter(void) {
  ft_finish_parameters cast = ft_finish_neutral;
  cast.cast_shift[0] = 0.02f;
  ft_recipe recipe = make_recipe(FT_RENDER_NEGATIVE);
  CHECK(ft_print_module_finish.compile(&ft_finish_neutral, &recipe, classic,
                                       &error) == 0);
  CHECK(ft_print_module_finish.compile(&cast, &recipe, finished, &error) == 0);
  float in[3] = {0.1f, 0.05f, 0.03f};
  float neutral_out[3];
  float cast_out[3];
  ft_apply_print(classic, in, neutral_out, 1);
  ft_apply_print(finished, in, cast_out, 1);
  CHECK(cast_out[0] > neutral_out[0]);
  CHECK(cast_out[0] / neutral_out[0] > cast_out[2] / neutral_out[2]);
}

int main(void) {
  classic = ft_new_print_render();
  CHECK(classic != NULL);
  finished = ft_new_print_render();
  CHECK(finished != NULL);
  test_a_neutral_finish_prints_exactly_as_the_classic_paper();
  test_a_neutral_colour_stage_gives_the_colour_back();
  test_saturation_scales_chroma_and_keeps_hue();
  test_a_band_turns_hue_near_its_centre_and_leaves_far_hues_alone();
  test_the_cube_follows_the_direct_colour_stage();
  test_a_coloured_finish_never_leaves_0_to_1_or_turns_nan();
  test_apply_print_in_place_equals_out_of_place();
  test_bw_stays_grey_and_a_warm_paper_tone_adds_red();
  test_bw_without_paper_tone_stays_grey_to_rounding();
  test_bw_paper_tone_is_strongest_in_the_shadows();
  test_a_positive_cast_prints_that_channel_lighter();
  ft_free_print_render(classic);
  ft_free_print_render(finished);
  return TEST_DONE();
}
