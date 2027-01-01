/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_scan_request.h"

#include <string.h>

#include "ft_geom.h"
#include "ft_scan_plan.h"

#define HIGH_MAGNIFICATION_BRACKET_STEP 500
#define FOCUS_STEP_ROUNDING 50
#define SINGLE_PASS_SMALLEST_FOCUS_STEP 1200
#define USE_THE_FOCUS_CURVE (-1)

static const uint32_t SCAN_CROP_HOLD_BEFORE_CALIBRATION_MS = 3000;

int ft_make_scan_request(const ft_job* j, const ft_holder* h, int scan,
                         int32_t ccd_centre_pixel, ft_crop_request* q) {
  const ft_job_frame* fr = NULL;
  ft_scan_options o;
  double y0, len, lo, hi;
  int i;
  for(i = 0; i < (int)j->frame_count && !fr; i++)
    if(j->frames[i].is_included && j->frames[i].scan_or_0 == scan)
      fr = &j->frames[i];
  ft_init_scan_options(&o, h);
  if(!fr || ft_get_scan_window(j, scan, &o, &y0, &len)) return -1;
  int32_t bin = ft_get_frame_bin(fr, ft_get_holder_scale_ceiling_ppi(h));
  ft_get_holder_ccd_reach_mm(h, fr->output_ppi, bin, ccd_centre_pixel, &lo,
                             &hi);
  if(!(lo > 0)) lo = 0;
  if(!(hi < h->width_mm)) hi = h->width_mm;
  memset(q, 0, sizeof *q);
  q->ppi = fr->output_ppi;
  q->bin_or_0_fastest = bin;
  q->x_mm = lo + FT_CROP_REACH_ROUNDING_INSET_MM;
  q->w_mm = hi - FT_CROP_REACH_ROUNDING_INSET_MM - q->x_mm;
  q->y_mm = y0;
  q->h_mm = len;
  q->ccd = q->optic = USE_THE_FOCUS_CURVE;
  q->focus_offset = j->shifted_focus_offset_steps;
  q->hold = SCAN_CROP_HOLD_BEFORE_CALIBRATION_MS;
  return 0;
}

bool ft_say_frame_cut_by_the_ccd(const ft_job_frame* frame,
                                 const ft_holder* holder,
                                 int32_t ccd_centre_pixel,
                                 ft_text_buffer* said) {
  double first_mm, last_mm;
  int32_t bin =
    ft_get_frame_bin(frame, ft_get_holder_scale_ceiling_ppi(holder));
  ft_get_holder_ccd_reach_mm(holder, frame->output_ppi, bin, ccd_centre_pixel,
                             &first_mm, &last_mm);
  double start_mm = frame->across_start_mm;
  double end_mm = start_mm + frame->across_width_mm;
  double near_lost_mm = first_mm - start_mm;
  double far_lost_mm = end_mm - last_mm;
  bool is_near_cut = near_lost_mm > 0;
  bool is_far_cut = far_lost_mm > 0;
  if(is_near_cut == false && is_far_cut == false) return false;
  ft_append_format(said,
                   "scan: frame %u at %.1f..%.1f mm: ", (unsigned)frame->number,
                   start_mm, end_mm);
  if(is_near_cut) {
    ft_append_format(said, "%.2f mm at the near edge%s", near_lost_mm,
                     is_far_cut ? " and " : "");
  }
  if(is_far_cut) {
    ft_append_format(said, "%.2f mm at the far edge", far_lost_mm);
  }
  ft_append_format(said, " %s past the CCD at %g ppi",
                   is_near_cut && is_far_cut ? "are" : "is", frame->output_ppi);
  return true;
}

long ft_get_scan_focus_step(const ft_lens* l, double scale, int bin) {
  long st = (long)(ft_estimate_depth_of_field95_steps(l, scale, bin) /
                     2 /
                     FOCUS_STEP_ROUNDING +
                   0.5) *
            FOCUS_STEP_ROUNDING;
  return st > HIGH_MAGNIFICATION_BRACKET_STEP ? st
                                              : HIGH_MAGNIFICATION_BRACKET_STEP;
}

long ft_get_single_pass_focus_step(const ft_lens* l, double scale, int bin) {
  long step = ft_get_scan_focus_step(l, scale, bin);
  return step > SINGLE_PASS_SMALLEST_FOCUS_STEP
           ? step
           : SINGLE_PASS_SMALLEST_FOCUS_STEP;
}

int ft_get_scan_todo(const ft_job* j, int scan) {
  int i;
  for(i = 0; i < (int)j->frame_count; i++)
    if(j->frames[i].is_included &&
       j->frames[i].scan_or_0 == scan &&
       !j->frames[i].was_scanned)
      return 1;
  return 0;
}
