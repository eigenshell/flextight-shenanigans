/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_sharpness: pinned to ft's old green_sharpness (values from the
 * pre-split ft code, characterization run, 2026-11-11; the same code and
 * flags, so exact ==). The strip is strip_raw's synth recipe: 5 full
 * frames at 4 + 38 k mm, 36 mm long, on the standard preview's axes. */
#include <stdlib.h>

#include "ft_preview.h"
#include "ft_sharpness.h"
#include "test/ftest.h"
#include "test/synth.h"

int main(void) {
  static float flat[64 * 64 * 3];
  ft_axes ax;
  synth_spec s;
  float *t, *ff;
  int lines, px, i, k;
  size_t n;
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

  /* a flat strip at full size */
  n = (size_t)lines * px * 3;
  ff = malloc(n * sizeof *ff);
  CHECK(ff != NULL);
  for(i = 0; i < (int)n; i++) ff[i] = 0.5f;
  CHECK(ft_measure_green_sharpness(ff, lines, px) == 0);
  free(ff);
  free(t);
  return TEST_DONE();
}
