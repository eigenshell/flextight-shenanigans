/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_share_job.h"

#include <string.h>

#include "ft_geom.h"
#include "ft_share.h"

#define HIGH_MAGNIFICATION_BRACKET_STEP 500
#define FOCUS_STEP_ROUNDING 50
#define USE_THE_FOCUS_CURVE (-1)

static const uint32_t SHARE_CROP_HOLD_BEFORE_CALIBRATION_MS = 3000;

int ft_make_share_request(const ft_job* j, const ft_holder* h, int g,
                          ft_crop_request* q) {
  const ft_job_frame* fr = NULL;
  ft_share_options o;
  double y0, len, lo, hi;
  int i;
  for(i = 0; i < (int)j->frame_count && !fr; i++)
    if(j->frames[i].is_included && j->frames[i].share_group_or_0 == g)
      fr = &j->frames[i];
  ft_init_share_options(&o, h->crop_along_max_mm);
  if(!fr || ft_get_share_group_window(j, g, &o, &y0, &len)) return -1;
  ft_get_ccd_reach_mm(fr->output_ppi, ft_get_frame_bin(fr), &lo, &hi);
  if(!(lo > 0)) lo = 0;
  if(!(hi < FT_CROP_ACROSS_MAX_MM)) hi = FT_CROP_ACROSS_MAX_MM;
  if(hi > h->crop_across_max_mm) hi = h->crop_across_max_mm;
  memset(q, 0, sizeof *q);
  q->ppi = fr->output_ppi;
  q->bin_or_0_fastest = ft_get_frame_bin(fr);
  q->x_mm = lo + FT_CROP_REACH_ROUNDING_INSET_MM;
  q->w_mm = hi - FT_CROP_REACH_ROUNDING_INSET_MM - q->x_mm;
  q->y_mm = y0;
  q->h_mm = len;
  q->ccd = q->optic = USE_THE_FOCUS_CURVE;
  q->focus_offset = j->shifted_focus_offset_steps;
  q->hold = SHARE_CROP_HOLD_BEFORE_CALIBRATION_MS;
  return 0;
}

long ft_get_share_focus_step(const ft_lens* l, double scale, int bin) {
  long st = (long)(ft_estimate_depth_of_field95_steps(l, scale, bin) /
                     2 /
                     FOCUS_STEP_ROUNDING +
                   0.5) *
            FOCUS_STEP_ROUNDING;
  return st > HIGH_MAGNIFICATION_BRACKET_STEP ? st
                                              : HIGH_MAGNIFICATION_BRACKET_STEP;
}

int ft_get_group_todo(const ft_job* j, int g) {
  int i;
  for(i = 0; i < (int)j->frame_count; i++)
    if(j->frames[i].is_included &&
       j->frames[i].share_group_or_0 == g &&
       !j->frames[i].was_scanned)
      return 1;
  return 0;
}
