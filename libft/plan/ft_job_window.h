/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A job frame's scan window: the crop request a frame, a share group or
 * a detail pass turns into, and the reach of the CCD at a ppi */
#ifndef FT_JOB_WINDOW_H
#define FT_JOB_WINDOW_H

#include <stdint.h>

#include "ft_holder.h"
#include "ft_job.h"

/* mm kept inside the crop reach (rounding) */
#define FT_JOB_EDGE_MM 0.01
/* ft_get_focus_span's "too narrow to bracket" result */
#define FT_FOCUS_NO_PEAK 2
/* mm kept clear of the reach on each side */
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

/* Across reach (mm) of a crop at ppi: the holder limit
 * (0..FT_CROP_X_MAX_MM) intersected with the CCD at the optical scale
 * ppi x bin. -1 for an unusable ppi. */
int ft_get_crop_reach(double ppi, double* lo, double* hi);
/* The part of [x0, x1] mm across a focus crop at ppi can use: 0 with *lo
 * and *hi set, FT_FOCUS_NO_PEAK when less than FT_FOCUS_W_MIN_MM remains */
int ft_get_focus_span(double ppi, double x0, double x1, double* lo, double* hi);
/* The scan request for a frame: its window plus a margin, clipped to the
 * holder and the CCD reach at the frame's ppi */
void ft_make_job_window(const ft_job_frame* fr, const ft_holder* h, long off,
                        ft_crop_request* q);
/* Per-frame focus centre: the frame's focus_offset, the strip's when 0. */
long ft_get_frame_focus_base(const ft_job* j, const ft_job_frame* fr);

#endif
