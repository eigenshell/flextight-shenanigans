/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Moved here unchanged from ft/main.c (crop_reach, focus_span,
 * job_window, frame_focus_base), apart from the names. */
#include "ft_job_window.h"

#include <math.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_geom.h"

/* Across reach (mm) of a crop at ppi: crop_scan's holder limit
 * (0..FT_CROP_X_MAX_MM) intersected with the CCD at the optical scale ppi x
 * bin (crop_scan refuses a window that runs off it). -1 for an unusable ppi. */
int ft_get_crop_reach(double ppi, double* lo, double* hi) {
  int bin;
  double scale;
  if(!(ppi >= 525 && ppi <= 6300) || (bin = ft_get_bin_for_ppi(ppi)) < 1)
    return -1;
  scale = ppi * bin;
  *lo = ft_get_mm_from_ccd_pixel(FT_CCD_FIRST_PIXEL, scale);
  *hi =
    ft_get_mm_from_ccd_pixel(FT_CCD_FIRST_PIXEL + FT_CCD_PIXEL_COUNT, scale);
  if(!(*lo > 0)) *lo = 0;
  if(!(*hi < FT_CROP_X_MAX_MM)) *hi = FT_CROP_X_MAX_MM;
  return 0;
}

/* The part of [x0, x1] mm across a focus crop at ppi can use: the crop
 * reach less FT_FOCUS_X_MARGIN_MM each side. 0 with *lo and *hi set,
 * FT_FOCUS_NO_PEAK when less than FT_FOCUS_W_MIN_MM remains. */
int ft_get_focus_span(double ppi, double x0, double x1, double* lo,
                      double* hi) {
  double a, b;
  if(ft_get_crop_reach(ppi, &a, &b)) return FT_FOCUS_NO_PEAK;
  a += FT_FOCUS_X_MARGIN_MM;
  b -= FT_FOCUS_X_MARGIN_MM;
  if(x0 > a) a = x0;
  if(x1 < b) b = x1;
  if(!(b - a >= FT_FOCUS_W_MIN_MM)) return FT_FOCUS_NO_PEAK;
  *lo = a;
  *hi = b;
  return 0;
}

/* Per-frame focus centre: the frame's focus_offset, the strip's when 0. */
long ft_get_frame_focus_base(const ft_job* j, const ft_job_frame* fr) {
  return fr->focus_offset_steps ? fr->focus_offset_steps
                                : j->focus_offset_steps;
}

/* The scan request for a frame: its window plus a margin (measured tilt
 * over the width + 0.3 mm), clipped to the holder and the CCD reach at
 * the frame's ppi but never into the window (crop_check then refuses). */
void ft_make_job_window(const ft_job_frame* fr, const ft_holder* h, long off,
                        ft_crop_request* q) {
  double margin, rlo, rhi, x0, x1, y0, y1;
  margin =
    fabs(tan(fr->tilt_degrees * 3.14159265358979 / 180)) * fr->width_mm + 0.3;
  if(ft_get_crop_reach(fr->ppi, &rlo, &rhi)) {
    rlo = 0; /* crop_check refuses the ppi */
    rhi = FT_CROP_X_MAX_MM;
  }
  rlo += FT_JOB_EDGE_MM;
  rhi -= FT_JOB_EDGE_MM;
  if(rhi > h->scan_width_mm) rhi = h->scan_width_mm;
  x0 = fr->across_start_mm - margin;
  if(x0 < rlo) x0 = rlo < fr->across_start_mm ? rlo : fr->across_start_mm;
  x1 = fr->across_start_mm + fr->width_mm + margin;
  if(x1 > rhi)
    x1 = rhi > fr->across_start_mm + fr->width_mm
           ? rhi
           : fr->across_start_mm + fr->width_mm;
  y0 = fr->along_start_mm - margin;
  if(y0 < 0) y0 = 0;
  y1 = fr->along_start_mm + fr->length_mm + margin;
  if(y1 > h->scan_length_mm) y1 = h->scan_length_mm;
  memset(q, 0, sizeof *q);
  q->ppi = fr->ppi;
  q->bin = fr->bin;
  q->x = x0;
  q->y = y0;
  q->w = x1 - x0;
  q->h = y1 - y0;
  q->ccd = q->optic = -1;
  q->focus_offset = off;
  q->hold = 3000; /* cmd_scan: >= g_first_hold first */
}
