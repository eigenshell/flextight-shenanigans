/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_pm.h"
#include "ft_print.h"
#include "test/ftest.h"

/* two compiled prints (~570 KB each): static, not on the stack */
static ft_print_render classic;
static ft_print_render finished;

static const float BASE[3] = {0.3f, 0.6f, 0.85f};
static const float RANGE[3] = {0.9f, 1.0f, 1.1f};

static ft_recipe make_recipe(ft_render_mode mode) {
  ft_recipe recipe;
  ft_init_recipe(&recipe, mode);
  memcpy(recipe.base_density, BASE, sizeof recipe.base_density);
  memcpy(recipe.range_density, RANGE, sizeof recipe.range_density);
  return recipe;
}

/* OKLab chroma and hue (degrees) of a linear Rec.2020 colour, through
 * the module's own stage with a neutral finish's inverse: measured by
 * the round trip below being exact */
static void get_chroma_hue(const double rgb[3], double* chroma, double* hue) {
  /* linear Rec.2020 -> OKLab, as ft_pm_finish.c */
  static const double TO_LMS[9] = {0.6166884418, 0.3601590705, 0.0230432935,
                                   0.2651401962, 0.6358564847, 0.0990302336,
                                   0.1001506451, 0.2040043234, 0.6963246774};
  static const double TO_LAB[9] = {0.2104542553, 0.7936177850,  -0.0040720468,
                                   1.9779984951, -2.4285922050, 0.4505937099,
                                   0.0259040371, 0.7827717662,  -0.8086757660};
  double lms[3];
  double lab[3];
  for(uint32_t r = 0; r < 3; r++) {
    lms[r] = cbrt(TO_LMS[3 * r] * rgb[0] +
                  TO_LMS[3 * r + 1] * rgb[1] +
                  TO_LMS[3 * r + 2] * rgb[2]);
  }
  for(uint32_t r = 0; r < 3; r++) {
    lab[r] = TO_LAB[3 * r] * lms[0] +
             TO_LAB[3 * r + 1] * lms[1] +
             TO_LAB[3 * r + 2] * lms[2];
  }
  *chroma = hypot(lab[1], lab[2]);
  *hue = atan2(lab[2], lab[1]) * 180 / 3.14159265358979323846;
}

int main(void) {
  ft_err error;

  /* a neutral finish prints exactly as the classic paper */
  for(int32_t mode = FT_RENDER_NEGATIVE; mode <= FT_RENDER_BW; mode++) {
    if(mode == FT_RENDER_SLIDE) continue;
    ft_recipe recipe = make_recipe((ft_render_mode)mode);
    CHECK(ft_compile_render(&recipe, &classic.compiled.render, &error) == 0);
    classic.kind = FT_PRINT_KIND_RENDER;
    CHECK(ft_print_module_finish.compile(&ft_finish_neutral, &recipe, &finished,
                                         &error) == 0);
    CHECK(finished.kind == FT_PRINT_KIND_FINISH);
    CHECK(finished.compiled.finish.has_colour == false);
    for(uint32_t step = 0; step <= 40; step++) {
      float t = powf(10, -2.5f * (float)step / 40);
      float in[3] = {t, t * 0.8f, t * 0.6f};
      float a[3];
      float b[3];
      ft_apply_print(&classic, in, a, 1);
      ft_apply_print(&finished, in, b, 1);
      for(uint32_t k = 0; k < 3; k++) CHECK_NEAR(b[k], a[k], 1e-6);
    }
  }

  /* the colour stage with a neutral finish gives the colour back */
  {
    double in[3] = {0.4, 0.2, 0.05};
    double out[3];
    ft_apply_finish_colour(&ft_finish_neutral, FT_RENDER_NEGATIVE, in, out);
    for(uint32_t k = 0; k < 3; k++) CHECK_NEAR(out[k], in[k], 1e-7);
  }

  /* saturation scales chroma and keeps hue */
  {
    ft_finish_parameters finish = ft_finish_neutral;
    finish.saturation = 1.3f;
    double in[3] = {0.30, 0.18, 0.10};
    double out[3];
    double c0, h0, c1, h1;
    ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, in, out);
    get_chroma_hue(in, &c0, &h0);
    get_chroma_hue(out, &c1, &h1);
    CHECK_NEAR(c1 / c0, 1.3, 1e-5);
    CHECK_NEAR(h1, h0, 1e-4);
  }

  /* a band turns hue near its centre, and leaves far hues alone */
  {
    ft_finish_parameters finish = ft_finish_neutral;
    /* green, centre 140 degrees */
    finish.bands[3].hue_degrees = -8;
    finish.bands[3].chroma = 1.2f;
    double green[3] = {0.08, 0.30, 0.06};
    double blue[3] = {0.05, 0.08, 0.40};
    double out[3];
    double c0, h0, c1, h1;
    get_chroma_hue(green, &c0, &h0);
    ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, green, out);
    get_chroma_hue(out, &c1, &h1);
    /* the green sits within a few degrees of the band's centre */
    CHECK(h0 > 125 && h0 < 155);
    CHECK(h1 < h0 - 6 && h1 > h0 - 8.01);
    CHECK(c1 / c0 > 1.15 && c1 / c0 < 1.2001);
    get_chroma_hue(blue, &c0, &h0);
    ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, blue, out);
    get_chroma_hue(out, &c1, &h1);
    CHECK_NEAR(h1, h0, 0.01);
    CHECK_NEAR(c1 / c0, 1, 1e-3);
  }

  /* a finish with colour: the cube follows the direct maths, and the
   * output never leaves 0..1 or turns NaN */
  {
    ft_finish_parameters finish = ft_finish_neutral;
    finish.contrast = 1.15f;
    finish.channel_contrast[2] = 0.95f;
    finish.shadow_hardness = 1.2f;
    finish.highlight_hardness = 0.8f;
    finish.saturation = 1.1f;
    finish.bands[0].chroma = 1.3f;
    finish.bands[5].hue_degrees = 5;
    finish.shadow_tint = (ft_finish_tint){210, 0.01f};
    finish.highlight_tint = (ft_finish_tint){80, 0.01f};
    ft_recipe recipe = make_recipe(FT_RENDER_NEGATIVE);
    ft_print_module_finish.set_recipe(&finish, &recipe);
    CHECK(ft_print_module_finish.compile(&finish, &recipe, &finished, &error) ==
          0);
    CHECK(finished.compiled.finish.has_colour == true);
    double worst = 0;
    for(uint32_t i = 0; i < 2000; i++) {
      /* a fixed walk through the colour cube */
      double rgb[3] = {fmod(i * 0.6180339887, 1), fmod(i * 0.4142135623, 1),
                       fmod(i * 0.7320508075, 1)};
      float in[3];
      float compiled[3];
      double direct[3];
      for(uint32_t k = 0; k < 3; k++) {
        rgb[k] = rgb[k] * rgb[k] * 0.9;
        in[k] = (float)rgb[k];
      }
      /* the cube on its own: identity render tables are not needed;
       * compare its interpolation with the direct stage */
      float position[3];
      for(uint32_t k = 0; k < 3; k++) {
        position[k] = sqrtf(in[k]) * (FT_FINISH_CUBE_SIZE - 1);
      }
      ft_interpolate_cube(&finished.compiled.finish.cube, position, compiled);
      ft_apply_finish_colour(&finish, FT_RENDER_NEGATIVE, rgb, direct);
      for(uint32_t k = 0; k < 3; k++) {
        double difference = fabs(compiled[k] - direct[k]);
        if(difference > worst) worst = difference;
      }
    }
    CHECK(worst < 4e-3);
    float extremes[] = {0,    1e-6f, 0.5f,  1.0f,    1.26f,
                        2.0f, NAN,   -1.0f, INFINITY};
    for(uint32_t i = 0; i < sizeof extremes / sizeof extremes[0]; i++) {
      float in[3] = {extremes[i], 0.3f, extremes[i]};
      float out[3];
      ft_apply_print(&finished, in, out, 1);
      for(uint32_t k = 0; k < 3; k++) CHECK(out[k] >= 0 && out[k] <= 1);
    }
  }

  /* b&w stays grey, unless the paper has a tone */
  {
    ft_finish_parameters finish = ft_finish_neutral;
    double grey[3] = {0.05, 0.05, 0.05};
    double out[3];
    ft_apply_finish_colour(&finish, FT_RENDER_BW, grey, out);
    CHECK_NEAR(out[0], out[2], 1e-6);
    finish.paper_tone = (ft_finish_tint){70, 0.03f};
    ft_apply_finish_colour(&finish, FT_RENDER_BW, grey, out);
    /* warm: more red than blue in the shadows */
    CHECK(out[0] > out[2] * 1.05);
  }
  return TEST_DONE();
}
