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

/* The 1 mm band a focus search crops in frame f (spec 2026-11-25 rule
 * 5): of ft_measure_band_texture's nine candidates, those with at least
 * half the most texture, then the one with the most light (the grain's
 * signal over the sensor's noise: a dense band at 6300 had none,
 * hardware 2026-11-25). Its centre (mm along), *score its texture (0
 * when no band fits: the frame's middle). */
double ft_find_focus_band(const float* t, int lines, int px, const ft_axes* ax,
                          const ft_job_frame* f, double* score);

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

/* The grain score (notes/specs/2026-11-25-focus-search-design.md): the
 * rms difference of neighbouring green values along the line over the
 * kept pairs, the sensor's noise in such a difference taken out, over
 * the kept pixels' mean:
 *   sqrt(mean(d^2) - mean(noise of the pair)) / mean(t)
 * A pair's noise: its dark-line variance plus (white - dark) x its
 * transmittance (shot noise grows with the signal), as the calibration
 * lines measured it (ft_measure_calibration_noise). Unlike
 * ft_measure_sharpness it blurs nothing: grain is the finest detail, and
 * the first that focus loses (survey crops at 6300 optics: 2.9x from
 * best to worst crop, against 1.25x).
 *
 * t                        lines x px x 3 transmittance (flat-fielded)
 * dark_pairs, white_pairs  px pair noises (pair x: x and x + 1), in
 *                          transmittance units squared
 * keep                     lines x px, nonzero: use; NULL: every pixel
 *
 * Returns the score (0 when the noise is all there is); NaN with fewer
 * than FT_GRAIN_PAIRS_MIN kept pairs or a mean <= 0. */
#define FT_GRAIN_PAIRS_MIN 100
double ft_measure_grain_sharpness(const float* t, uint32_t lines, uint32_t px,
                                  const float* dark_pairs,
                                  const float* white_pairs,
                                  const uint8_t* keep);

/* Base pixels (unexposed film: no picture, no holes, no edge print) of
 * columns first_column .. end_column - 1 marked in keep (lines x px,
 * the others left as they are): green within FT_BASE_BAND of the
 * columns' median, then eroded FT_BASE_ERODE pixels (off edges of holes
 * and marks). Returns the pixels marked; 0 when out of memory. */
#define FT_BASE_BAND 0.25
#define FT_BASE_ERODE 3
uint32_t ft_mark_base_pixels(const float* t, uint32_t lines, uint32_t px,
                             uint32_t first_column, uint32_t end_column,
                             uint8_t* keep);

#endif
