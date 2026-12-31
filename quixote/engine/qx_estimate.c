/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_estimate.h"

#include <stdint.h>

#include "ft.h"
#include "ft_scan_plan.h"
#include "ft_scan_time.h"
#include "qx_exposure.h"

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

int32_t qx_estimate_frame_seconds(const ft_job_frame* frame,
                                  const ft_crop_request* request,
                                  const ft_holder* holder_or_null,
                                  uint32_t focus_crop_count,
                                  uint32_t exposure_x100, double* seconds,
                                  ft_err* error) {
  ft_frame_time_inputs inputs = {request->ppi,
                                 (uint32_t)request->bin_or_0_fastest,
                                 get_own_window_length_mm(frame, request),
                                 qx_get_window_pixels_per_line(request),
                                 exposure_x100,
                                 focus_crop_count,
                                 holder_or_null};
  return ft_estimate_frame_seconds(&inputs, seconds, error);
}
