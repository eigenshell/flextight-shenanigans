/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_ESTIMATE_H
#define QX_ESTIMATE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_dmax_cal.h"
#include "ft_focus.h"
#include "ft_job.h"
#include "ft_scan_request.h"
#include "qx_exposure.h"
#include "qx_strip_view.h"

typedef struct qx_frame_estimate {
  bool is_seconds_known;
  double seconds;
  qx_frame_exposure exposure;
} qx_frame_estimate;

qx_frame_estimate qx_estimate_frame(const qx_strip_view* strip,
                                    const ft_dmax_table* dmax,
                                    const ft_lens* lens,
                                    const ft_job_frame* frame,
                                    const ft_crop_request* request,
                                    uint32_t focus_crop_count);

#endif
