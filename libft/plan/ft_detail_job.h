/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A detail job's passes as scans: the crop request of a pass and the
 * bytes its frame files take */
#ifndef FT_DETAIL_JOB_H
#define FT_DETAIL_JOB_H

#include "ft_detail.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_job_window.h"

/* the pass's scan window: its frames' boxes + FT_DETAIL_MARGIN_MM along,
 * the whole reach of the bin-1 optics across, and the middle of their
 * focus offsets. -1 if no frame. */
int ft_make_detail_window(const ft_job* j, int pass, const ft_holder* h,
                          ft_crop_request* q, ft_detail_scan* ds);
/* bytes the pass's frame files take */
double ft_estimate_detail_bytes(const ft_job* j, int pass,
                                const ft_detail_scan* ds);

#endif
