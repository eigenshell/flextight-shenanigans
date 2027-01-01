/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_geom.h"

#define SCALE_TOLERANCE 1e-6
#define LOWEST_CROP_PPI 525.0
#define NONSENSE_POSITION_STEPS 2e9

static const int32_t BINS_LARGEST_FIRST[] = {12, 6, 4, 3, 2, 1};
#define BIN_COUNT (sizeof BINS_LARGEST_FIRST / sizeof BINS_LARGEST_FIRST[0])

const ft_lens ft_lens_default = {
  .film_steps = 1468601.0,
  .image_distance_offset_steps = 268105.0,
  .focal_length_steps = 317836.0,
  .pixel_pitch_inches = 3.4799e-4,
  .correction_count = 5,
  .correction_scale_ppi = {1200, 1500, 2000, 3000, 6300},
  .correction_tandem_steps = {-11278, -4778, -1358, 0, 0},
  .ccd_centre_pixel = FT_DEFAULT_CCD_CENTRE_PIXEL,
};

static bool is_scale_in_range(double scale_ppi) {
  return scale_ppi >= FT_CURVE_TRUSTED_MIN_SCALE_PPI - SCALE_TOLERANCE &&
         scale_ppi <= FT_SCALE_MAX_PPI + SCALE_TOLERANCE;
}

double ft_get_lens_correction(const ft_lens* lens, double scale_ppi) {
  uint32_t count = lens->correction_count;
  const double* scales = lens->correction_scale_ppi;
  const double* offsets = lens->correction_tandem_steps;
  if(count < 1 || count > FT_LENS_CORRECTION_MAX) return 0;
  if(scale_ppi <= scales[0]) return offsets[0];
  for(uint32_t index = 1; index < count; index++) {
    if(scale_ppi <= scales[index]) {
      double below = scales[index - 1];
      double above = scales[index];
      return offsets[index - 1] + (scale_ppi - below) /
                                    (above - below) *
                                    (offsets[index] - offsets[index - 1]);
    }
  }
  return offsets[count - 1];
}

double ft_estimate_depth_of_field95_steps(const ft_lens* lens, double scale_ppi,
                                          int32_t bin) {
  double magnification = lens->pixel_pitch_inches * scale_ppi;
  int32_t bin_at_least_1 = bin > 0 ? bin : 1;
  return FT_DEPTH_OF_FIELD95_K *
         (1 + magnification) /
         (magnification * magnification) *
         bin_at_least_1;
}

int32_t ft_get_bin_for_ppi(double ppi, double scale_ceiling_ppi) {
  for(size_t index = 0; index < BIN_COUNT; index++) {
    int32_t bin = BINS_LARGEST_FIRST[index];
    if(ppi * bin <= scale_ceiling_ppi + SCALE_TOLERANCE) return bin;
  }
  return -1;
}

bool ft_is_ppi_supported(double ppi, double scale_ceiling_ppi) {
  int32_t bin = ft_get_bin_for_ppi(ppi, scale_ceiling_ppi);
  if(ppi < LOWEST_CROP_PPI || bin < 0) return false;
  return is_scale_in_range(ppi * bin);
}

static bool is_lens_finite_and_positive(const ft_lens* lens) {
  return isfinite(lens->pixel_pitch_inches) &&
         lens->pixel_pitch_inches > 0 &&
         isfinite(lens->focal_length_steps) &&
         lens->focal_length_steps > 0 &&
         isfinite(lens->film_steps) &&
         lens->film_steps > 0 &&
         isfinite(lens->image_distance_offset_steps);
}

static bool is_position_valid(double position_steps) {
  return isfinite(position_steps) &&
         position_steps >= 0 &&
         position_steps <= NONSENSE_POSITION_STEPS;
}

static int64_t round_non_negative_to_step(double non_negative_steps) {
  return (int64_t)(non_negative_steps + 0.5);
}

static double find_ccd_position_with_its_own_focal_length(const ft_lens* lens,
                                                          double magnification,
                                                          double scale_ppi) {
  double object_to_image_distance =
    lens->ccd_focal_length_steps_or_0_same_as_lens *
    (2 + magnification + 1 / magnification);
  return lens->film_steps +
         ft_get_lens_correction(lens, scale_ppi) +
         lens->image_distance_offset_steps -
         object_to_image_distance;
}

int32_t ft_find_optics_positions(const ft_lens* lens, double scale_ppi,
                                 int64_t* ccd_steps, int64_t* lens_steps) {
  if(is_scale_in_range(scale_ppi) == false) return -1;
  return ft_find_optics_positions_at_any_scale(lens, scale_ppi, ccd_steps,
                                               lens_steps);
}

int32_t ft_find_optics_positions_at_any_scale(const ft_lens* lens,
                                              double scale_ppi,
                                              int64_t* ccd_steps,
                                              int64_t* lens_steps) {
  if(isfinite(scale_ppi) == false || !(scale_ppi > 0)) return -1;
  if(is_lens_finite_and_positive(lens) == false) return -1;

  double magnification = lens->pixel_pitch_inches * scale_ppi;
  double object_distance = lens->focal_length_steps * (1 + 1 / magnification);
  double image_distance = lens->focal_length_steps * (1 + magnification);
  double lens_position = lens->film_steps -
                         object_distance +
                         ft_get_lens_correction(lens, scale_ppi);
  double ccd_position =
    lens->ccd_focal_length_steps_or_0_same_as_lens > 0
      ? find_ccd_position_with_its_own_focal_length(lens, magnification,
                                                    scale_ppi)
      : lens_position + lens->image_distance_offset_steps - image_distance;
  if(is_position_valid(lens_position) == false) return -1;
  if(is_position_valid(ccd_position) == false) return -1;

  *lens_steps = round_non_negative_to_step(lens_position);
  *ccd_steps = round_non_negative_to_step(ccd_position);
  return 0;
}

int32_t ft_find_focused_optics_positions(const ft_lens* lens, double scale_ppi,
                                         int64_t tandem_offset_steps,
                                         int64_t* ccd_steps,
                                         int64_t* lens_steps) {
  int64_t curve_ccd_steps;
  int64_t curve_lens_steps;
  if(ft_find_optics_positions(lens, scale_ppi, &curve_ccd_steps,
                              &curve_lens_steps) != 0) {
    return -1;
  }
  *ccd_steps = curve_ccd_steps + tandem_offset_steps;
  *lens_steps = curve_lens_steps + tandem_offset_steps;
  return 0;
}

bool ft_are_positions_safe(int64_t ccd_steps, int64_t lens_steps) {
  return ccd_steps >= FT_SCAN_CCD_MIN_STEPS &&
         ccd_steps <= FT_SCAN_CCD_MAX_STEPS &&
         lens_steps >= FT_SCAN_LENS_MIN_STEPS &&
         lens_steps <= FT_SCAN_LENS_MAX_STEPS &&
         lens_steps - ccd_steps >= FT_SCAN_GAP_MIN_STEPS;
}
