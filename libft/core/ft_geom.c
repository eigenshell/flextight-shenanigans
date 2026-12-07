/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_geom.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define MM_PER_INCH 25.4
#define UM_PER_INCH 25400
#define REFERENCE_SCALE_PPI 6000.0

typedef struct optics_correction {
  double nominal_scale_ppi;
  double real_over_nominal_scale;
  double real_axis_pixel;
} optics_correction;

static const optics_correction CORRECTIONS[] = {
  {.nominal_scale_ppi = 1500.0,
   .real_over_nominal_scale = 1491.5 / 1500.0,
   .real_axis_pixel = 4132.9},
  {.nominal_scale_ppi = 2000.0,
   .real_over_nominal_scale = 1992.4 / 2000.0,
   .real_axis_pixel = 4140.5},
  {.nominal_scale_ppi = 3150.0,
   .real_over_nominal_scale = 1.0,
   .real_axis_pixel = FT_CCD_AXIS_PIXEL},
};
#define CORRECTION_COUNT (sizeof CORRECTIONS / sizeof CORRECTIONS[0])

typedef struct effective_optics {
  double scale_ppi;
  double axis_pixel;
} effective_optics;

static size_t find_first_correction_at_or_above(double scale_ppi) {
  size_t above_index = 1;
  while(scale_ppi > CORRECTIONS[above_index].nominal_scale_ppi) above_index++;
  return above_index;
}

static effective_optics get_effective_optics(double scale_ppi) {
  const optics_correction* first = &CORRECTIONS[0];
  const optics_correction* last = &CORRECTIONS[CORRECTION_COUNT - 1];
  effective_optics optics;

  if(scale_ppi >= last->nominal_scale_ppi) {
    optics.scale_ppi = scale_ppi;
    optics.axis_pixel = FT_CCD_AXIS_PIXEL;
    return optics;
  }
  if(scale_ppi <= first->nominal_scale_ppi) {
    optics.scale_ppi = scale_ppi * first->real_over_nominal_scale;
    optics.axis_pixel = first->real_axis_pixel;
    return optics;
  }

  size_t above_index = find_first_correction_at_or_above(scale_ppi);
  const optics_correction* below = &CORRECTIONS[above_index - 1];
  const optics_correction* above = &CORRECTIONS[above_index];

  double fraction_from_below_to_above =
    (scale_ppi - below->nominal_scale_ppi) /
    (above->nominal_scale_ppi - below->nominal_scale_ppi);
  double real_over_nominal_scale =
    below->real_over_nominal_scale +
    fraction_from_below_to_above *
      (above->real_over_nominal_scale - below->real_over_nominal_scale);
  optics.scale_ppi = scale_ppi * real_over_nominal_scale;
  optics.axis_pixel = below->real_axis_pixel +
                      fraction_from_below_to_above *
                        (above->real_axis_pixel - below->real_axis_pixel);
  return optics;
}

int64_t ft_get_output_pixels_from_mm(double mm, double ppi) {
  return (int64_t)(mm / MM_PER_INCH * ppi + 0.5);
}

int64_t ft_get_window_pixels_from_um(int64_t um, int64_t ppi) {
  return (2 * um * ppi + UM_PER_INCH) / (2 * UM_PER_INCH);
}

double ft_get_ccd_pixel_from_mm(double across_holder_mm, double scale_ppi) {
  effective_optics optics = get_effective_optics(scale_ppi);
  double reference_pixel =
    across_holder_mm / MM_PER_INCH * REFERENCE_SCALE_PPI +
    FT_CCD_PIXEL_AT_WINDOW_X_0;
  double distance_from_axis = reference_pixel - optics.axis_pixel;
  return optics.axis_pixel +
         distance_from_axis * optics.scale_ppi / REFERENCE_SCALE_PPI;
}

double ft_get_across_mm_from_ccd_pixel(double ccd_pixel, double scale_ppi) {
  effective_optics optics = get_effective_optics(scale_ppi);
  double distance_from_axis = ccd_pixel - optics.axis_pixel;
  double reference_pixel = optics.axis_pixel + distance_from_axis *
                                                 REFERENCE_SCALE_PPI /
                                                 optics.scale_ppi;
  return (reference_pixel - FT_CCD_PIXEL_AT_WINDOW_X_0) *
         MM_PER_INCH /
         REFERENCE_SCALE_PPI;
}

double ft_get_ccd_pixel_from_output(double window_x_output_pixel,
                                    double output_pixel, uint32_t bin) {
  return (window_x_output_pixel + output_pixel) * bin +
         FT_CCD_PIXEL_AT_WINDOW_X_0;
}

void ft_get_ccd_reach_mm(double ppi, int32_t bin, double* first_across_mm,
                         double* last_across_mm) {
  double scale_ppi = ppi * bin;
  *first_across_mm =
    ft_get_across_mm_from_ccd_pixel(FT_CCD_PIXEL_AT_WINDOW_X_0, scale_ppi);
  *last_across_mm = ft_get_across_mm_from_ccd_pixel(
    FT_CCD_PIXEL_AT_WINDOW_X_0 + FT_CCD_PIXELS_READ, scale_ppi);
}

long ft_get_index_from_mm(double position_mm, double first_mm,
                          double mm_per_index, int last_index) {
  double index = floor((position_mm - first_mm) / mm_per_index + 0.5);
  if(!(index >= 0)) return -1;
  if(index > last_index) return (long)last_index + 1;
  return (long)index;
}
