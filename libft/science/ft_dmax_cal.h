/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Dmax measured from a scan's calibration lines.
 *
 * Every scan, the preview included, first reads 250 calibration lines:
 * dark ones (lamp off), then white ones (lamp on, no film), then a few
 * more as the lamp goes off. Per channel:
 *
 *   span  = mean over the pixels of (white - dark)       [DN]
 *   sigma = the read noise of the dark lines             [DN]
 *   Dmax  = log10(span / sigma)
 *
 * Dmax is the densest film the scan can still see through: below a
 * transmittance of sigma / span the signal drowns in the read noise. A
 * brighter lamp raises the span and so the Dmax; sigma belongs to the
 * CCD's electronics (~3 DN at every scale, measured 2026-11-17).
 *
 * sigma is each dark pixel's spread about its own mean (fixed pattern is
 * not noise) and about its line's own offset (drift moves a whole line).
 * Only the dark lines before the first white line count: the lines
 * after the white ones are the lamp going out, and some of those still
 * carry light in places while their mean is dark (seen 2026-10-14: 52 DN
 * of "noise" instead of 3).
 *
 * Pure C99 (no I/O, no allocation). */
#ifndef FT_DMAX_CAL_H
#define FT_DMAX_CAL_H

#include <stdint.h>

#include "ft.h"

/* the ADC's largest raw value */
#define FT_RAW_MAX 16383
/* a measurement whose channels' sigmas differ more than this many times
 * is refused: the dark lines are not clean */
#define FT_DMAX_SIGMA_RATIO_MAX 2.0
/* the most rows a table keeps (one per optical scale) */
#define FT_DMAX_TABLE_MAX 8
/* room for when a measurement was taken: the caller's text, one word */
#define FT_DMAX_TAKEN_MAX 32

/* What one calibration burst measured. Channels are red, green, blue. */
typedef struct ft_dmax_measure {
  /* the optical scale (ppi x bin) the burst was read at */
  double scale_ppi;
  /* the lines used: dark ones before the white ones, and white ones */
  uint32_t dark_lines;
  uint32_t white_lines;
  /* the mean dark level, DN */
  double dark[3];
  /* the mean white - dark, DN */
  double span[3];
  /* the read noise, DN */
  double sigma[3];
  /* log10(span / sigma) */
  double dmax[3];
  /* when: the caller's text without spaces ("2026-11-17"), or "" */
  char taken[FT_DMAX_TAKEN_MAX];
} ft_dmax_measure;

/* The measurements kept for one scanner, one row per optical scale,
 * oldest first. Start one with {0}. */
typedef struct ft_dmax_table {
  uint32_t count;
  ft_dmax_measure rows[FT_DMAX_TABLE_MAX];
} ft_dmax_table;

/* Measure Dmax from the calibration lines.
 *
 * calibration  lines x pixels x 3 raw values
 * scale_ppi    the optical scale (ppi x bin) they were read at
 * measure      receives the result; taken is left ""
 *
 * Returns 0, or -1 with error filled, and no measurement, when: there
 * are fewer than FT_NOISE_MIN_DARK dark lines before the white ones or
 * fewer than FT_NOISE_MIN_WHITE white lines; any white value is
 * FT_RAW_MAX (clipped: the span would be too small); a channel has no
 * span or no noise; or the channels' sigmas differ more than
 * FT_DMAX_SIGMA_RATIO_MAX times. */
int32_t ft_measure_dmax(const uint16_t* calibration, uint32_t lines,
                        uint32_t pixels, double scale_ppi,
                        ft_dmax_measure* measure, ft_err* error);

/* Put measure into table: it replaces the row at the same scale, and
 * becomes the newest (last) row. A full table drops its oldest row. */
void ft_put_dmax_measure(ft_dmax_table* table, const ft_dmax_measure* measure);

#endif
