/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Moved here unchanged from ft/main.c (green_sharpness, textured_band),
 * apart from the names. */
#include "ft_sharpness.h"

#include <math.h>
#include <stdlib.h>

#include "ft_focus.h"
#include "ft_geom.h"

/* sharpness of the green channel of a lines x px RGB image; NaN when out
 * of memory (ft_find_peak refuses non-finite values) */
double ft_measure_green_sharpness(const float* t, int lines, int px) {
  size_t i, n = (size_t)lines * px;
  float* gch = malloc((n ? n : 1) * sizeof *gch);
  double s;
  if(!gch) return NAN;
  for(i = 0; i < n; i++) gch[i] = t[i * 3 + 1];
  s = ft_measure_sharpness(gch, px, lines);
  free(gch);
  return s;
}

/* most textured 1 mm band of a frame, by preview sharpness: centre (mm
 * along) returned, *score = its sharpness (0 if no band fits) */
double ft_measure_band_texture(const float* t, int lines, int px,
                               const ft_axes* ax, const ft_job_frame* f,
                               double* score) {
  double best_y = f->along_start_mm + f->length_mm / 2;
  int k;
  *score = 0;
  for(k = 1; k <= 9; k++) {
    double yc = f->along_start_mm + 2 + (f->length_mm - 4) * k / 10.0;
    long l0 =
      ft_get_index_from_mm(yc - 0.5, ax->first_line_mm, ax->mm_per_line, lines);
    long l1 =
      ft_get_index_from_mm(yc + 0.5, ax->first_line_mm, ax->mm_per_line, lines);
    long c0 = ft_get_index_from_mm(f->across_start_mm, ax->first_pixel_mm,
                                   ax->mm_per_pixel, px);
    long c1 = ft_get_index_from_mm(f->across_start_mm + f->width_mm,
                                   ax->first_pixel_mm, ax->mm_per_pixel, px);
    double s;
    float* band;
    long l, c;
    if(c0 < 0) /* across: the part inside the preview */
      c0 = 0;
    if(c1 > px) c1 = px;
    if(l0 < 0 || l1 > lines || l1 - l0 < 3 || c1 - c0 < 3) continue;
    band = malloc((size_t)(l1 - l0) * (c1 - c0) * sizeof *band);
    if(!band) continue;
    for(l = l0; l < l1; l++)
      for(c = c0; c < c1; c++)
        band[(size_t)(l - l0) * (c1 - c0) + (c - c0)] =
          t[((size_t)l * px + c) * 3 + 1];
    s = ft_measure_sharpness(band, (int)(c1 - c0), (int)(l1 - l0));
    free(band);
    if(s > *score) {
      *score = s;
      best_y = yc;
    }
  }
  return best_y;
}
