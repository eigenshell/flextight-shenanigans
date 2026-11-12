/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sharpness of a corrected preview strip (lines x px RGB transmittance):
 * the whole green channel, or the most textured band of a frame (where a
 * focus bracket aims) */
#ifndef FT_SHARPNESS_H
#define FT_SHARPNESS_H

#include "ft_detect.h"
#include "ft_job.h"

/* sharpness of the green channel of a lines x px RGB image; NaN when out
 * of memory (ft_find_peak refuses non-finite values) */
double ft_measure_green_sharpness(const float* t, int lines, int px);
/* most textured 1 mm band of a frame, by preview sharpness: centre (mm
 * along) returned, *score = its sharpness (0 if no band fits) */
double ft_measure_band_texture(const float* t, int lines, int px,
                               const ft_axes* ax, const ft_job_frame* f,
                               double* score);

#endif
