/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_GEOM_H
#define FT_GEOM_H

#include <stdint.h>

#define FT_CCD_CENTRE_KEY "ccd_centre"
#define FT_DEFAULT_CCD_CENTRE_PIXEL 4000
#define FT_CCD_CENTRE_MAX_PIXELS_FROM_DEFAULT 100
#define FT_CCD_PIXEL_AT_WINDOW_X_0 144.0
#define FT_CCD_PIXELS_READ 7992
#define FT_CCD_ROW_SPACING_LINES_AT_BIN_1 12

#define FT_DRUM_TRAVEL_MM 232.0

typedef struct ft_axes {
  double line_0_centre_along_mm;
  double mm_per_line;
  double pixel_0_centre_across_mm;
  double mm_per_pixel;
} ft_axes;

int32_t ft_get_usable_ccd_centre_pixel(int32_t stored_pixel);

double ft_get_ccd_pixel_from_mm(double across_holder_mm, double scale_ppi,
                                int32_t ccd_centre_pixel);

int64_t ft_get_output_pixels_from_mm(double mm, double ppi);

int64_t ft_get_window_pixels_from_um(int64_t um, int64_t ppi);

double ft_get_across_mm_from_ccd_pixel(double ccd_pixel, double scale_ppi,
                                       int32_t ccd_centre_pixel);

double ft_get_ccd_pixel_from_output(double window_x_output_pixel,
                                    double output_pixel, uint32_t bin);

void ft_get_ccd_reach_mm(double ppi, int32_t bin, int32_t ccd_centre_pixel,
                         double* first_across_mm, double* last_across_mm);

long ft_get_index_from_mm(double position_mm, double first_mm,
                          double mm_per_index, int last_index);

#endif
