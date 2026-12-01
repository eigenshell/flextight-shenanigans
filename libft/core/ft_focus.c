/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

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

int32_t ft_get_bin_for_ppi(double ppi) {
  for(size_t index = 0; index < BIN_COUNT; index++) {
    int32_t bin = BINS_LARGEST_FIRST[index];
    if(ppi * bin <= FT_SCALE_MAX_PPI + SCALE_TOLERANCE) return bin;
  }
  return -1;
}

bool ft_is_ppi_supported(double ppi) {
  int32_t bin = ft_get_bin_for_ppi(ppi);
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

int32_t ft_find_optics_positions(const ft_lens* lens, double scale_ppi,
                                 int64_t* ccd_steps, int64_t* lens_steps) {
  if(is_scale_in_range(scale_ppi) == false) return -1;
  if(is_lens_finite_and_positive(lens) == false) return -1;

  double magnification = lens->pixel_pitch_inches * scale_ppi;
  double object_distance = lens->focal_length_steps * (1 + 1 / magnification);
  double image_distance = lens->focal_length_steps * (1 + magnification);
  double lens_position = lens->film_steps -
                         object_distance +
                         ft_get_lens_correction(lens, scale_ppi);
  double ccd_position =
    lens_position + lens->image_distance_offset_steps - image_distance;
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

static double find_parabola_top_through_three_points(double x0, double y0,
                                                     double x1, double y1,
                                                     double x2, double y2) {
  double numerator =
    (x1 - x0) * (x1 - x0) * (y1 - y2) - (x1 - x2) * (x1 - x2) * (y1 - y0);
  double denominator = (x1 - x0) * (y1 - y2) - (x1 - x2) * (y1 - y0);
  return denominator != 0 ? x1 - 0.5 * numerator / denominator : x1;
}

ft_peak_result ft_find_peak(const int64_t* positions_ascending,
                            const double* values, uint32_t point_count,
                            double* peak_position) {
  if(point_count < 3) return FT_PEAK_NONE;
  for(uint32_t index = 0; index < point_count; index++) {
    if(isfinite(values[index]) == false) return FT_PEAK_NONE;
  }
  uint32_t top = 0;
  for(uint32_t index = 1; index < point_count; index++) {
    if(values[index] > values[top]) top = index;
  }
  if(top == 0 || top == point_count - 1) {
    *peak_position = (double)positions_ascending[top];
    return FT_PEAK_AT_END;
  }

  *peak_position = find_parabola_top_through_three_points(
    (double)positions_ascending[top - 1], values[top - 1],
    (double)positions_ascending[top], values[top],
    (double)positions_ascending[top + 1], values[top + 1]);
  return FT_PEAK_FOUND;
}
