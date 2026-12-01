/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_job.h"
#include "ft_preview.h"
#include "ft_sharpness.h"
#include "test/ftest.h"
#include "test/synth.h"

static const double PRE_SPLIT_FT_RUN_FRAME_BOXES[5][4] = {
  {4.0640000000000001, 35.995428571428569, 4.1131873015872165,
   23.996952380951736},
  {42.091428571428573, 35.995428571428569, 4.1131873015872165,
   23.996952380951736},
  {80.070476190476185, 35.995428571428576, 4.1131873015872165,
   23.996952380951736},
  {118.04952380952381, 36.0438095238095, 4.1131873015872165,
   23.996952380951736},
  {156.07695238095235, 35.99542857142859, 4.1131873015872165,
   23.996952380951736}};

static ft_job_frame frames[5];
static ft_axes ax;
static float* strip;
static int lines, px;
static float flat[64 * 64 * 3];

static void make_strip_raw_synth_strip(void) {
  synth_spec s;
  int i, k;
  memset(frames, 0, sizeof frames);
  for(i = 0; i < 5; i++) {
    frames[i].along_start_mm = PRE_SPLIT_FT_RUN_FRAME_BOXES[i][0];
    frames[i].along_length_mm = PRE_SPLIT_FT_RUN_FRAME_BOXES[i][1];
    frames[i].across_start_mm = PRE_SPLIT_FT_RUN_FRAME_BOXES[i][2];
    frames[i].across_width_mm = PRE_SPLIT_FT_RUN_FRAME_BOXES[i][3];
  }
  ft_get_preview_axes(ft_find_preview("standard"), FT_PREVIEW_FIRST_PIXEL, &ax);
  synth_default(&s, FT_FILM_NEGATIVE);
  s.x_mm_at_pixel_0 = ax.pixel_0_centre_across_mm;
  s.x_mm_per_px = ax.mm_per_pixel;
  s.y_mm_per_line = ax.mm_per_line;
  for(k = 0; k < 5; k++) synth_add(&s, 4.0 + 38.0 * k, 36.0, 0);
  strip = synth_malloc_preview(&s, NULL);
  CHECK(strip != NULL);
  lines = s.lines;
  px = s.px;
  CHECK(lines == 4795 && px == 666);
  for(i = 0; i < 64 * 64 * 3; i++) flat[i] = 0.5f;
}

static void test_green_sharpness_of_the_synth_strip_and_a_flat_one(void) {
  CHECK(ft_measure_green_sharpness(strip, lines, px) == 0.098807832939984935);
  CHECK(ft_measure_green_sharpness(flat, 64, 64) == 0);
}

static void test_focus_band_is_the_brightest_of_the_textured_ones(void) {
  const ft_job_frame* f = &frames[0];
  const int bright_candidate = 3;
  double score = -1,
         bright_y = f->along_start_mm +
                    2 +
                    (f->along_length_mm - 4) * bright_candidate / 10.0;
  float* dim = malloc((size_t)lines * px * 3 * sizeof *dim);
  CHECK(dim != NULL);
  for(int l = 0; l < lines; l++) {
    double mm = ax.line_0_centre_along_mm + l * ax.mm_per_line;
    double gain = fabs(mm - bright_y) <= 0.6 ? 1.0 : 0.1;
    for(int c = 0; c < px * 3; c++) {
      dim[(size_t)l * px * 3 + c] =
        (float)(strip[(size_t)l * px * 3 + c] * gain);
    }
  }
  CHECK(ft_find_focus_band(dim, lines, px, &ax, f, &score) == bright_y);
  CHECK(score > 0);
  free(dim);
}

static void test_focus_band_of_too_small_a_strip_is_the_middle_scoring_0(void) {
  double score = -1;
  CHECK(ft_find_focus_band(flat, 64, 64, &ax, &frames[0], &score) ==
        22.061714285714285);
  CHECK(score == 0);
}

static void test_flat_full_size_strip_has_no_textured_band(void) {
  size_t n = (size_t)lines * px * 3;
  float* ff = malloc(n * sizeof *ff);
  int i;
  CHECK(ff != NULL);
  for(i = 0; i < (int)n; i++) ff[i] = 0.5f;
  CHECK(ft_measure_green_sharpness(ff, lines, px) == 0);
  for(i = 0; i < 5; i++) {
    double score = -1;
    ft_find_focus_band(ff, lines, px, &ax, &frames[i], &score);
    CHECK(score == 0);
  }
  free(ff);
}

static void test_sharpness_of_an_image_under_5_pixels_is_0(void) {
  CHECK(ft_measure_sharpness(flat, 4, 64) == 0);
  CHECK(ft_measure_sharpness(flat, 64, 4) == 0);
}

static void test_sharpness_is_independent_of_gain(void) {
  enum { W = 64, H = 64 };
  static float image[W * H], brighter[W * H];
  int i;
  for(i = 0; i < W * H; i++) {
    image[i] = strip[((size_t)(1000 + i / W) * px + 200 + i % W) * 3 + 1];
    brighter[i] = image[i] * 4;
  }
  double sharpness = ft_measure_sharpness(image, W, H);
  CHECK(sharpness > 0);
  CHECK_NEAR(ft_measure_sharpness(brighter, W, H), sharpness, 1e-6 * sharpness);
}

int main(void) {
  make_strip_raw_synth_strip();
  test_green_sharpness_of_the_synth_strip_and_a_flat_one();
  test_focus_band_is_the_brightest_of_the_textured_ones();
  test_focus_band_of_too_small_a_strip_is_the_middle_scoring_0();
  test_flat_full_size_strip_has_no_textured_band();
  test_sharpness_of_an_image_under_5_pixels_is_0();
  test_sharpness_is_independent_of_gain();
  free(strip);
  return TEST_DONE();
}
