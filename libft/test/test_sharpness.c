/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_sharpness: pinned to ft's old green_sharpness and textured_band
 * (values from the pre-split ft code, characterization run,
 * 2026-11-11; the same code and flags, so exact ==). The strip is
 * strip_raw's synth recipe: 5 full frames at 4 + 38 k mm, 36 mm long, on
 * the standard preview's axes, frames from ft_detect_frames. */
#include <math.h>
#include <stdlib.h>

#include "ft_detect.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_preview.h"
#include "ft_sharpness.h"
#include "test/ftest.h"
#include "test/synth.h"
/* the run's values per frame: its box, the band's y and score */
/* the run's per-frame band: frame box, band y, score */
static const double FRAME[5][4] = {{4.0640000000000001, 35.995428571428569,
                                    4.1131873015872165, 23.996952380951736},
                                   {42.091428571428573, 35.995428571428569,
                                    4.1131873015872165, 23.996952380951736},
                                   {80.070476190476185, 35.995428571428576,
                                    4.1131873015872165, 23.996952380951736},
                                   {118.04952380952381, 36.0438095238095,
                                    4.1131873015872165, 23.996952380951736},
                                   {156.07695238095235, 35.99542857142859,
                                    4.1131873015872165, 23.996952380951736}};
static const double BAND_Y[5] = {31.660342857142854, 63.28868571428572,
                                 94.868647619047621, 139.2758095238095,
                                 170.87512380952379};
static const double BAND_SCORE[5] = {0.053499352057784763, 0.053425432824549132,
                                     0.053462655799374773, 0.053367704574324618,
                                     0.053463287083535496};
/* tbffN.y: the flat full-size strip keeps each frame's middle */
static const double FLAT_Y[5] = {22.061714285714285, 60.089142857142861,
                                 98.068190476190466, 136.07142857142856,
                                 174.07466666666664};

int main(void) {
  static ft_layout L;
  static ft_job sj;
  static float flat[64 * 64 * 3];
  ft_axes ax;
  synth_spec s;
  ft_err e;
  float *t, *ff;
  int lines, px, i, k;
  size_t n;
  const ft_holder* h = ft_find_holder("24x217");
  CHECK(h != NULL);
  ft_get_preview_axes(ft_find_preview("standard"), FT_PREVIEW_FIRST_PIXEL, &ax);
  synth_default(&s, FT_FILM_NEGATIVE);
  s.x_mm0 = ax.first_pixel_mm;
  s.x_mm_per_px = ax.mm_per_pixel;
  s.y_mm_per_line = ax.mm_per_line;
  for(k = 0; k < 5; k++) synth_add(&s, 4.0 + 38.0 * k, 36.0, 0);
  t = synth_preview(&s);
  CHECK(t != NULL);
  lines = s.lines;
  px = s.px;
  CHECK(lines == 4795 && px == 666);

  /* ft_measure_green_sharpness: the synth strip, and flat ones */
  CHECK(ft_measure_green_sharpness(t, lines, px) == 0.098807832939984935);
  for(i = 0; i < 64 * 64 * 3; i++) flat[i] = 0.5f;
  CHECK(ft_measure_green_sharpness(flat, 64, 64) == 0);

  /* ft_measure_band_texture on the detected frames */
  CHECK(ft_detect_frames(t, lines, px, &ax, FT_FILM_NEGATIVE, h, &L, &e) == 0);
  ft_convert_layout_to_job(&L, h, FT_FILM_NEGATIVE, 2000, 0, &sj);
  CHECK(sj.frame_count == 5);
  for(i = 0; i < 5; i++) {
    const ft_job_frame* f = &sj.frames[i];
    double score = -1;
    CHECK(f->along_start_mm == FRAME[i][0]);
    CHECK(f->length_mm == FRAME[i][1]);
    CHECK(f->across_start_mm == FRAME[i][2]);
    CHECK(f->width_mm == FRAME[i][3]);
    CHECK(ft_measure_band_texture(t, lines, px, &ax, f, &score) == BAND_Y[i]);
    CHECK(score == BAND_SCORE[i]);
  }
  {
    /* too small a strip: no band fits, the frame's middle, score 0 */
    double score = -1;
    CHECK(ft_measure_band_texture(flat, 64, 64, &ax, &sj.frames[0], &score) ==
          22.061714285714285);
    CHECK(score == 0);
  }

  /* ft_find_focus_band (spec 2026-11-25 rule 5): frame 1's candidates
   * all textured alike (the synth strip's frame as it is, each line's
   * green times 0.1 except candidate 3's band, times 1): the bright one,
   * not the most textured; the strip as it is: the same as the most
   * textured when that is the brightest */
  {
    const ft_job_frame* f = &sj.frames[0];
    double score = -1,
           bright_y = f->along_start_mm + 2 + (f->length_mm - 4) * 3 / 10.0;
    float* dim = malloc((size_t)lines * px * 3 * sizeof *dim);
    CHECK(dim != NULL);
    for(int l = 0; l < lines; l++) {
      double mm = ax.first_line_mm + l * ax.mm_per_line;
      double gain = fabs(mm - bright_y) <= 0.6 ? 1.0 : 0.1;
      for(int c = 0; c < px * 3; c++) {
        dim[(size_t)l * px * 3 + c] = (float)(t[(size_t)l * px * 3 + c] * gain);
      }
    }
    CHECK(ft_find_focus_band(dim, lines, px, &ax, f, &score) == bright_y);
    CHECK(score > 0);
    free(dim);
    /* too small a strip: the frame's middle, score 0 */
    CHECK(ft_find_focus_band(flat, 64, 64, &ax, f, &score) ==
          22.061714285714285);
    CHECK(score == 0);
  }

  /* a flat strip at full size: every band fits, none textured */
  n = (size_t)lines * px * 3;
  ff = malloc(n * sizeof *ff);
  CHECK(ff != NULL);
  for(i = 0; i < (int)n; i++) ff[i] = 0.5f;
  CHECK(ft_measure_green_sharpness(ff, lines, px) == 0);
  for(i = 0; i < 5; i++) {
    double score = -1;
    CHECK(ft_measure_band_texture(ff, lines, px, &ax, &sj.frames[i], &score) ==
          FLAT_Y[i]);
    CHECK(score == 0);
  }
  free(ff);
  free(t);
  return TEST_DONE();
}
