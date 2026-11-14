/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A share job's windows as scans: the crop request of a group, whether
 * a group is still to scan, and the focus bracket's step at its optics */
#ifndef FT_SHARE_JOB_H
#define FT_SHARE_JOB_H

#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_job_window.h"

/* A share job's window for group g: from its first frame - margin to its
 * last + margin along (ft_get_share_group_window) and the whole reach
 * across at the group's optics. -1 if the group has no included frame. */
int ft_make_share_request(const ft_job* j, const ft_holder* h, int g,
                          ft_crop_request* q);
/* 1 while group g has an included frame not yet done, else 0 */
int ft_get_group_todo(const ft_job* j, int g);
/* The 95 % depth of field in tandem steps at an optical scale and bin
 * (ft_estimate_depth_of_field95 on lens l) */
double ft_get_focus_dof95(const ft_lens* l, double scale, int bin);
/* A share bracket's step: half the depth of field, never under 500 */
long ft_get_share_focus_step(const ft_lens* l, double scale, int bin);

#endif
