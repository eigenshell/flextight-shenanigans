/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The passive in-scan focus check (notes/specs/2026-11-14-focus-map-
 * design.md section 7): no extra moves. A no-reference metric for every
 * window, and the soft test both rules use. UNTUNED: the thresholds are
 * placeholders until hardware data tunes them (deliberate +-DOF95/2
 * offsets on back-to-back short scans); until then the page only shows
 * a flag (advisory). */
#ifndef FT_FOCUS_CHECK_H
#define FT_FOCUS_CHECK_H

#include <stdbool.h>
#include <stdint.h>

/* the checked window's region against its check crop at the same offset */
#define FT_FOCUS_CHECK_T_REF 0.8
/* a window's band ratio against the strip's median */
#define FT_FOCUS_CHECK_T_NR 0.7

/* The ratio of high-band (Nyquist/2..Nyquist) to mid-band
 * (Nyquist/8..Nyquist/4) energy of one plane (width x height floats, row
 * by row): the mean squared Haar detail (neighbour pairs along rows and
 * down columns, halved) of the plane over that of the plane halved twice
 * (2 x 2 means). White noise gives 16. NaN when the plane is under 8 x 8,
 * has no level-3 energy, or memory runs out. */
double ft_measure_band_ratio(const float* plane, uint32_t width,
                             uint32_t height);

/* Whether value is soft against reference: value < threshold x
 * reference. False when either is not finite or reference <= 0. */
bool ft_is_focus_soft(double value, double reference, double threshold);

#endif
