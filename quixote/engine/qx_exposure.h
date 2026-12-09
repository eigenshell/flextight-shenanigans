/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_EXPOSURE_H
#define QX_EXPOSURE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_dmax_cal.h"
#include "ft_focus.h"
#include "ft_job.h"
#include "ft_line_period.h"
#include "ft_scan_request.h"
#include "qx_strip_view.h"

typedef enum qx_hdr_verdict {
  QX_HDR_USABLE,
  QX_HDR_NOT_NEEDED,
  QX_HDR_NO_DMAX,
  QX_HDR_NO_PREVIEW,
  QX_HDR_LINE_TIME_NOT_MEASURED,
  QX_HDR_DRUM_CANNOT_SLOW,
  QX_HDR_VERDICT_COUNT
} qx_hdr_verdict;

typedef struct qx_frame_exposure {
  qx_hdr_verdict verdict;
  uint32_t exposure_x100;
} qx_frame_exposure;

const char* qx_say_why_hdr_is_not_usable_or_null(qx_hdr_verdict verdict);

void qx_advise_frame_exposure(const qx_strip_view* strip,
                              const ft_dmax_table* dmax, const ft_lens* lens,
                              const ft_job_frame* frame,
                              double planned_scale_ppi, uint32_t window_ppi,
                              ft_line_period_setting setting,
                              qx_frame_exposure* advice);

int64_t qx_get_window_ppi(const ft_crop_request* request);

uint32_t qx_get_window_pixels_per_line(const ft_crop_request* request);

ft_line_period_setting qx_get_window_line_period_setting(
  const ft_crop_request* request);

qx_frame_exposure qx_advise_frame_in_its_window(const qx_strip_view* strip,
                                                const ft_dmax_table* dmax,
                                                const ft_lens* lens,
                                                const ft_job_frame* frame,
                                                const ft_crop_request* request);

#endif
