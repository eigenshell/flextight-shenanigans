/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sharpness of a corrected preview strip (lines x px RGB transmittance):
 * the whole green channel, or the most textured band of a frame (where a
 * focus bracket aims); and the single-channel metric both use */
#ifndef FT_SHARPNESS_H
#define FT_SHARPNESS_H

#include <stdint.h>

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

/* The sharpness of a single-channel linear image: the rms Sobel gradient
 * of the 3x3-box-denoised image over its mean (~relative step per pixel;
 * independent of gain).
 *
 * image   height rows of width values
 *
 * Returns the sharpness; 0 when width or height is under 5 or the mean
 * is 0; NaN when memory runs out. */
double ft_measure_sharpness(const float* image, uint32_t width,
                            uint32_t height);

#endif
