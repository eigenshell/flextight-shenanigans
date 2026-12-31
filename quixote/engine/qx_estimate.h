/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_ESTIMATE_H
#define QX_ESTIMATE_H

#include <stdint.h>

#include "ft.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_scan_request.h"

int32_t qx_estimate_frame_seconds(const ft_job_frame* frame,
                                  const ft_crop_request* request,
                                  const ft_holder* holder_or_null,
                                  uint32_t focus_crop_count,
                                  uint32_t exposure_x100, double* seconds,
                                  ft_err* error);

#endif
