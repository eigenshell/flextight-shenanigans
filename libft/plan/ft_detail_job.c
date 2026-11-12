/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Moved here unchanged from ft/main.c (detail_window, detail_bytes),
 * apart from the names. */
#include "ft_detail_job.h"

#include <limits.h>
#include <string.h>

#include "ft_dplan.h"
#include "ft_geom.h"
#include "ft_tiff.h"

/* the pass's scan window: its frames' boxes + FT_DETAIL_MARGIN_MM along,
 * the whole reach of the bin-1 optics across (detection sees the hole
 * rows), and the middle of their focus offsets. -1 if no frame. */
int ft_make_detail_window(const ft_job* j, int pass, const ft_holder* h,
                          ft_crop_request* q, ft_detail_scan* ds) {
  double y0 = 1e9, y1 = -1e9, lo, hi, ppi = 0;
  long flo = LONG_MAX, fhi = LONG_MIN;
  int i, n = 0;
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->pass != pass) continue;
    if(f->along_start_mm < y0) y0 = f->along_start_mm;
    if(f->along_start_mm + f->length_mm > y1)
      y1 = f->along_start_mm + f->length_mm;
    if(f->focus_offset_steps < flo) flo = f->focus_offset_steps;
    if(f->focus_offset_steps > fhi) fhi = f->focus_offset_steps;
    ppi = f->ppi;
    n++;
  }
  if(!n) return -1;
  y0 -= FT_DETAIL_MARGIN_MM;
  y1 += FT_DETAIL_MARGIN_MM;
  if(y0 < 0) y0 = 0;
  if(y1 > h->scan_length_mm) y1 = h->scan_length_mm;
  ft_get_ccd_reach_mm(ppi, FT_DETAIL_BIN, &lo, &hi);
  lo += FT_JOB_EDGE_MM;
  hi -= FT_JOB_EDGE_MM;
  if(lo < FT_JOB_EDGE_MM) lo = FT_JOB_EDGE_MM;
  if(hi > FT_CROP_X_MAX_MM - FT_JOB_EDGE_MM)
    hi = FT_CROP_X_MAX_MM - FT_JOB_EDGE_MM;
  if(hi > h->scan_width_mm) hi = h->scan_width_mm;
  memset(q, 0, sizeof *q);
  q->ppi = ppi;
  q->bin = FT_DETAIL_BIN;
  q->x = lo;
  q->w = hi - lo;
  q->y = y0;
  q->h = y1 - y0;
  q->ccd = q->optic = -1;
  q->focus_offset = ft_get_focus_middle(flo, fhi);
  q->hold = 3000;
  ft_make_detail_scan(ppi, FT_DETAIL_BIN, q->x, q->w, q->y, q->h, ds);
  return 0;
}

/* bytes the pass's frame files take */
double ft_estimate_detail_bytes(const ft_job* j, int pass,
                                const ft_detail_scan* ds) {
  ft_tiff_kind k =
    ft_get_detail_kind(j->detail, j->detail_format, j->detail_bw);
  double sum = 0;
  int i, r[4];
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    if(!f->is_included || f->pass != pass) continue;
    if(ft_find_scan_ranges(
         ds, f->along_start_mm - FT_DETAIL_MARGIN_MM,
         f->along_start_mm + f->length_mm + FT_DETAIL_MARGIN_MM,
         f->across_start_mm - FT_DETAIL_MARGIN_MM,
         f->across_start_mm + f->width_mm + FT_DETAIL_MARGIN_MM, r) == 0)
      sum += ft_estimate_tiff_bytes(k, r[1] - r[0], r[3] - r[2]);
  }
  return sum;
}
