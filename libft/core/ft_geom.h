/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Holder millimetres <-> CCD pixels.
 *
 * Across the film, millimetres are defined at the reference scale of 6000
 * CCD pixels per inch. Any other scale magnifies about the optical axis
 * (measured 2026-10-12 at 3150..6300). Below 3150 a measured correction
 * for the focus curve's optics applies; see ft_geom.c.
 *
 * "scale" is always ppi x bin: CCD pixels per inch of film (nominal). */
#ifndef FT_GEOM_H
#define FT_GEOM_H

#include <stdint.h>

/* the CCD pixel on the optical axis; every scale magnifies about it */
#define FT_CCD_AXIS_PIXEL 4118.0
/* the CCD pixel under output pixel 0 when the line starts at x = 0 */
#define FT_CCD_FIRST_PIXEL 144.0
/* CCD pixels the scanner reads: the preview's 666 px x bin 12 */
#define FT_CCD_PIXEL_COUNT 7992
/* Lines between the CCD's red, green and blue rows at bin 1. The rows
 * sit side by side on the CCD, so one colour reaches a point on the film
 * this many lines after the next; at bin b it is 12 / b lines. */
#define FT_CCD_ROW_SPACING_LINES 12

/* the crop window's limits, mm; Sancho refuses beyond them */
#define FT_CROP_X_MAX_MM 32.0
#define FT_CROP_Y_MAX_MM 231.0

/* Where the lines and pixels of an image sit on the holder:
 *   along:  mm = first_line_mm + line * mm_per_line
 *   across: mm = first_pixel_mm + pixel * mm_per_pixel */
typedef struct ft_axes {
  /* holder mm along the strip at the centre of line 0 */
  double first_line_mm;
  /* mm along the strip from one line to the next */
  double mm_per_line;
  /* holder mm across the strip at the centre of pixel 0 */
  double first_pixel_mm;
  /* mm across the strip from one pixel to the next */
  double mm_per_pixel;
} ft_axes;

/* Convert a position across the film to a CCD pixel.
 *
 * position_mm  millimetres across the holder
 * scale_ppi    the optical scale, ppi x bin
 *
 * Returns the CCD pixel (fractional) that sees position_mm. */
double ft_get_ccd_pixel_from_mm(double position_mm, double scale_ppi);

/* Convert a CCD pixel to a position across the film; the inverse of
 * ft_get_ccd_pixel_from_mm.
 *
 * ccd_pixel  the CCD pixel (fractional)
 * scale_ppi  the optical scale, ppi x bin
 *
 * Returns the position in millimetres across the holder. */
double ft_get_mm_from_ccd_pixel(double ccd_pixel, double scale_ppi);

/* Find the first CCD pixel behind one output pixel.
 *
 * A scan line starts at output pixel line_start_pixel, and each output
 * pixel sums bin CCD pixels.
 *
 * line_start_pixel  the output pixel the line starts at (the window's x)
 * output_pixel      the output pixel within the line, from 0
 * bin               CCD pixels per output pixel
 *
 * Returns the first CCD pixel of that output pixel. */
double ft_get_ccd_pixel_from_output(double line_start_pixel,
                                    double output_pixel, uint32_t bin);

/* The part of the holder across the strip, in mm, that the CCD covers at
 * the optics ppi x bin. */
void ft_get_ccd_reach_mm(double ppi, int32_t bin, double* first_mm,
                         double* last_mm);

/* mm -> pixel index, clamped to -1..n+1 (NaN -> -1) so a bad window
 * cannot run away; callers treat <0 and >n as outside */
long ft_get_index_from_mm(double mm, double mm0, double per, int n);

#endif
