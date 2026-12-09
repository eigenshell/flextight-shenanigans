/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_estimate.h"

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_plan.h"
#include "ft_scan_plan.h"
#include "ft_scan_time.h"
#include "qx_exposure.h"

static bool is_estimate_missing_an_input(const ft_job_frame* frame,
                                         qx_hdr_verdict verdict) {
  bool has_hdr_without_its_exposure = frame->wants_hdr &&
                                      verdict != QX_HDR_USABLE &&
                                      verdict != QX_HDR_NOT_NEEDED;
  return verdict == QX_HDR_NO_PREVIEW || has_hdr_without_its_exposure;
}

static double get_own_window_length_mm(const ft_job_frame* frame,
                                       const ft_crop_request* group_window) {
  double start = frame->along_start_mm - FT_SCAN_CREEP_MARGIN_ALONG_MM;
  double end = frame->along_start_mm +
               frame->along_length_mm +
               FT_SCAN_CREEP_MARGIN_ALONG_MM;
  double group_end = group_window->y_mm + group_window->h_mm;
  if(start < group_window->y_mm) start = group_window->y_mm;
  if(end > group_end) end = group_end;
  return end - start;
}

qx_frame_estimate qx_estimate_frame(const qx_strip_view* strip,
                                    const ft_dmax_table* dmax,
                                    const ft_lens* lens,
                                    const ft_job_frame* frame,
                                    const ft_crop_request* request,
                                    uint32_t focus_crop_count) {
  qx_frame_estimate estimate = {false, 0, {QX_HDR_NOT_NEEDED, 0}};
  estimate.exposure =
    qx_advise_frame_in_its_window(strip, dmax, lens, frame, request);
  if(is_estimate_missing_an_input(frame, estimate.exposure.verdict))
    return estimate;
  bool is_hdr_used =
    frame->wants_hdr && estimate.exposure.verdict == QX_HDR_USABLE;
  ft_frame_time_inputs inputs = {
    request->ppi,
    (uint32_t)request->bin_or_0_fastest,
    get_own_window_length_mm(frame, request),
    qx_get_window_pixels_per_line(request),
    is_hdr_used ? estimate.exposure.exposure_x100 : FT_EXPOSURE_STOCK_X100,
    focus_crop_count};
  ft_err error;
  estimate.is_seconds_known =
    ft_estimate_frame_seconds(&inputs, &estimate.seconds, &error) == 0;
  return estimate;
}
