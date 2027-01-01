/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_geom.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MM_PER_INCH 25.4
#define UM_PER_INCH 25400
#define REFERENCE_SCALE_PPI 6000.0

typedef struct scale_correction {
  double nominal_scale_ppi;
  double real_over_nominal_scale;
} scale_correction;

static const scale_correction CORRECTIONS[] = {
  {1500.0, 1491.5 / 1500.0},
  {2000.0, 1992.4 / 2000.0},
  {3150.0, 1.0},
};
#define CORRECTION_COUNT (sizeof CORRECTIONS / sizeof CORRECTIONS[0])

static double get_real_scale_ppi(double scale_ppi) {
  const scale_correction* below = &CORRECTIONS[0];
  if(scale_ppi <= below->nominal_scale_ppi) {
    return scale_ppi * below->real_over_nominal_scale;
  }
  for(size_t index = 1; index < CORRECTION_COUNT; index++) {
    const scale_correction* above = &CORRECTIONS[index];
    if(scale_ppi < above->nominal_scale_ppi) {
      double fraction_from_below_to_above =
        (scale_ppi - below->nominal_scale_ppi) /
        (above->nominal_scale_ppi - below->nominal_scale_ppi);
      return scale_ppi *
             (below->real_over_nominal_scale +
              fraction_from_below_to_above * (above->real_over_nominal_scale -
                                              below->real_over_nominal_scale));
    }
    below = above;
  }
  return scale_ppi;
}

int32_t ft_get_usable_ccd_centre_pixel(int32_t stored_pixel) {
  bool is_near_the_default =
    stored_pixel >=
      FT_DEFAULT_CCD_CENTRE_PIXEL - FT_CCD_CENTRE_MAX_PIXELS_FROM_DEFAULT &&
    stored_pixel <=
      FT_DEFAULT_CCD_CENTRE_PIXEL + FT_CCD_CENTRE_MAX_PIXELS_FROM_DEFAULT;
  return is_near_the_default ? stored_pixel : FT_DEFAULT_CCD_CENTRE_PIXEL;
}

int64_t ft_get_output_pixels_from_mm(double mm, double ppi) {
  return (int64_t)(mm / MM_PER_INCH * ppi + 0.5);
}

int64_t ft_get_window_pixels_from_um(int64_t um, int64_t ppi) {
  return (2 * um * ppi + UM_PER_INCH) / (2 * UM_PER_INCH);
}

double ft_get_ccd_pixel_from_mm(double across_holder_mm, double scale_ppi,
                                int32_t ccd_centre_pixel) {
  double reference_pixel = across_holder_mm / MM_PER_INCH * REFERENCE_SCALE_PPI;
  return FT_CCD_PIXEL_AT_WINDOW_X_0 +
         ccd_centre_pixel +
         (reference_pixel - ccd_centre_pixel) *
           get_real_scale_ppi(scale_ppi) /
           REFERENCE_SCALE_PPI;
}

double ft_get_across_mm_from_ccd_pixel(double ccd_pixel, double scale_ppi,
                                       int32_t ccd_centre_pixel) {
  double distance_from_centre =
    ccd_pixel - FT_CCD_PIXEL_AT_WINDOW_X_0 - ccd_centre_pixel;
  double reference_pixel = ccd_centre_pixel + distance_from_centre *
                                                REFERENCE_SCALE_PPI /
                                                get_real_scale_ppi(scale_ppi);
  return reference_pixel * MM_PER_INCH / REFERENCE_SCALE_PPI;
}

double ft_get_ccd_pixel_from_output(double window_x_output_pixel,
                                    double output_pixel, uint32_t bin) {
  return (window_x_output_pixel + output_pixel) * bin +
         FT_CCD_PIXEL_AT_WINDOW_X_0;
}

void ft_get_ccd_reach_mm(double ppi, int32_t bin, int32_t ccd_centre_pixel,
                         double* first_across_mm, double* last_across_mm) {
  double scale_ppi = ppi * bin;
  *first_across_mm = ft_get_across_mm_from_ccd_pixel(
    FT_CCD_PIXEL_AT_WINDOW_X_0, scale_ppi, ccd_centre_pixel);
  *last_across_mm = ft_get_across_mm_from_ccd_pixel(
    FT_CCD_PIXEL_AT_WINDOW_X_0 + FT_CCD_PIXELS_READ, scale_ppi,
    ccd_centre_pixel);
}

long ft_get_index_from_mm(double position_mm, double first_mm,
                          double mm_per_index, int last_index) {
  double index = floor((position_mm - first_mm) / mm_per_index + 0.5);
  if(!(index >= 0)) return -1;
  if(index > last_index) return (long)last_index + 1;
  return (long)index;
}
