/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Moved here unchanged from ft/main.c (share_request, share_focus_step,
 * group_todo), apart from the names and the lens: the step read ft's
 * global g_lens, it is the parameter l now. */
#include "ft_share_job.h"

#include <string.h>

#include "ft_geom.h"
#include "ft_share.h"

/* A share job's window for group g: from its first frame - margin to its
 * last + margin along (ft_get_share_group_window, as the planner priced it)
 * and the whole reach across at the group's optics (the line rate does not
 * depend on the width).
 * -1 if the group has no included frame. */
int ft_make_share_request(const ft_job* j, const ft_holder* h, int g,
                          ft_crop_request* q) {
  const ft_job_frame* fr = NULL;
  ft_share_options o;
  double y0, len, lo, hi;
  int i;
  for(i = 0; i < (int)j->frame_count && !fr; i++)
    if(j->frames[i].is_included && j->frames[i].group == g) fr = &j->frames[i];
  ft_init_share_options(&o, h->scan_length_mm);
  if(!fr || ft_get_share_group_window(j, g, &o, &y0, &len)) return -1;
  ft_get_ccd_reach_mm(fr->ppi, ft_get_frame_bin(fr), &lo, &hi);
  if(!(lo > 0)) lo = 0;
  if(!(hi < FT_CROP_X_MAX_MM)) hi = FT_CROP_X_MAX_MM;
  if(hi > h->scan_width_mm) hi = h->scan_width_mm;
  memset(q, 0, sizeof *q);
  q->ppi = fr->ppi;
  q->bin = ft_get_frame_bin(fr);
  q->x = lo + FT_JOB_EDGE_MM;
  q->w = hi - FT_JOB_EDGE_MM - q->x;
  q->y = y0;
  q->h = len;
  q->ccd = q->optic = -1;
  q->focus_offset = j->focus_offset_steps;
  q->hold = 3000; /* cmd_scan: >= g_first_hold first */
  return 0;
}

/* A share bracket's step: half the depth of field (5 crops span +-1
 * DOF95, so the peak stands out of the 3 % flat cut-off), never under
 * the 500 the high-magnification brackets use. ~2200 at 1705 bin 1. */
long ft_get_share_focus_step(const ft_lens* l, double scale, int bin) {
  long st =
    (long)(ft_estimate_depth_of_field95(l, scale, bin) / 2 / 50 + 0.5) * 50;
  return st > 500 ? st : 500;
}

/* 1 while group g has an included frame not yet done, else 0 */
int ft_get_group_todo(const ft_job* j, int g) {
  int i;
  for(i = 0; i < (int)j->frame_count; i++)
    if(j->frames[i].is_included &&
       j->frames[i].group == g &&
       !j->frames[i].is_done)
      return 1;
  return 0;
}
