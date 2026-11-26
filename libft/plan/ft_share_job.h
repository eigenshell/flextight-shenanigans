/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A share job's windows as scans: the crop request of a group, whether
 * a group is still to scan, and the focus bracket's step at its optics */
#ifndef FT_SHARE_JOB_H
#define FT_SHARE_JOB_H

#include <stdint.h>

#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_job.h"

/* mm kept inside the crop reach (rounding) */
#define FT_JOB_EDGE_MM 0.01
/* mm a focus band keeps clear of the reach on each side */
#define FT_FOCUS_X_MARGIN_MM 0.3
/* narrower band: not worth a bracket */
#define FT_FOCUS_W_MIN_MM 2.0

/* One synthesized crop. ccd/optic >= 0: use them (after the safety check);
 * otherwise the focus curve for ppi x bin with focus_offset added to the
 * CCD and the lens (tandem), or to the CCD alone with ccd_only. */
typedef struct {
  double ppi, x, y, w, h; /* mm */
  int bin;                /* 0: the fastest (ft_get_bin_for_ppi) */
  long ccd, optic, focus_offset;
  int ccd_only; /* offset on the CCD alone (calibration) */
  long keep;
  uint32_t hold;
  const char* out;
} ft_crop_request;

/* A share job's window for group g: from its first frame - margin to its
 * last + margin along (ft_get_share_group_window) and the whole reach
 * across at the group's optics. -1 if the group has no included frame. */
int ft_make_share_request(const ft_job* j, const ft_holder* h, int g,
                          ft_crop_request* q);
/* 1 while group g has an included frame not yet done, else 0 */
int ft_get_group_todo(const ft_job* j, int g);
/* A share bracket's step: half the depth of field, never under 500 */
long ft_get_share_focus_step(const ft_lens* l, double scale, int bin);

#endif
