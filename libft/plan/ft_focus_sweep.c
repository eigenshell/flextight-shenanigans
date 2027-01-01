/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_sweep.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "ft_format.h"
#include "ft_geom.h"
#include "ft_motor_positions_page.h"
#include "ft_scan_request.h"

#define CROPS_PER_EXTENSION 3
#define FINE_CROPS_PER_SIDE 1
#define FINE_CROPS_PER_SPACING 2
#define LARGEST_CORRECTION_STEPS 50000.0
#define CLEAR_RISE_MIN_SCORE 0.02
#define CLEAR_RISE_MIN_SHARE 0.05

const double FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[FT_FOCUS_SWEEP_SCALE_COUNT] = {
  FT_CURVE_TRUSTED_MIN_SCALE_PPI, 3000, FT_SCALE_MAX_PPI};

static int32_t find_motor_offset_range(const ft_lens* lens, double scale_ppi,
                                       int64_t* lowest_steps,
                                       int64_t* highest_steps) {
  int64_t ccd, lens_steps;
  if(ft_find_optics_positions(lens, scale_ppi, &ccd, &lens_steps) != 0)
    return -1;
  int64_t down_to_ccd_end = FT_SCAN_CCD_MIN_STEPS - ccd;
  int64_t down_to_lens_end = FT_SCAN_LENS_MIN_STEPS - lens_steps;
  int64_t up_to_ccd_end = FT_SCAN_CCD_MAX_STEPS - ccd;
  int64_t up_to_lens_end = FT_SCAN_LENS_MAX_STEPS - lens_steps;
  *lowest_steps =
    down_to_ccd_end > down_to_lens_end ? down_to_ccd_end : down_to_lens_end;
  *highest_steps =
    up_to_ccd_end < up_to_lens_end ? up_to_ccd_end : up_to_lens_end;
  return 0;
}

int32_t ft_begin_focus_sweep(ft_focus_sweep* sweep, const ft_lens* lens,
                             double scale_ppi, ft_err* error) {
  memset(sweep, 0, sizeof *sweep);
  sweep->crop_spacing_steps = ft_get_single_pass_focus_step(lens, scale_ppi, 1);
  if(find_motor_offset_range(lens, scale_ppi, &sweep->lowest_motor_offset_steps,
                             &sweep->highest_motor_offset_steps) != 0 ||
     sweep->lowest_motor_offset_steps > sweep->highest_motor_offset_steps) {
    return ft_fail(error, "determine focus: %g ppi is outside the motor range",
                   scale_ppi);
  }
  return 0;
}

int32_t ft_add_focus_sweep_crop(ft_focus_sweep* sweep, int64_t offset_steps,
                                double score, ft_err* error) {
  if(sweep->crop_count == FT_FOCUS_SWEEP_CROPS_MAX)
    return ft_fail(error, "determine focus: too many crops");
  if(isfinite(score) == false || score < 0)
    return ft_fail(error, "determine focus: a crop could not be measured");
  uint32_t at = sweep->crop_count;
  while(at > 0 && sweep->ascending_offsets_steps[at - 1] > offset_steps) at--;
  if(at > 0 && sweep->ascending_offsets_steps[at - 1] == offset_steps)
    return ft_fail(error, "determine focus: an offset twice");
  size_t moved = sweep->crop_count - at;
  memmove(&sweep->ascending_offsets_steps[at + 1],
          &sweep->ascending_offsets_steps[at],
          moved * sizeof sweep->ascending_offsets_steps[0]);
  memmove(&sweep->scores[at + 1], &sweep->scores[at],
          moved * sizeof sweep->scores[0]);
  sweep->ascending_offsets_steps[at] = offset_steps;
  sweep->scores[at] = score;
  sweep->crop_count++;
  return 0;
}

static void ask_for_crop_unless_out_of_reach_or_measured(
  const ft_focus_sweep* sweep, int64_t offset,
  ft_focus_sweep_verdict* verdict) {
  if(offset < sweep->lowest_motor_offset_steps ||
     offset > sweep->highest_motor_offset_steps ||
     sweep->crop_count + verdict->next_count >= FT_FOCUS_SWEEP_CROPS_MAX) {
    return;
  }
  for(uint32_t i = 0; i < sweep->crop_count; i++) {
    if(sweep->ascending_offsets_steps[i] == offset) return;
  }
  verdict->next_offsets_steps[verdict->next_count++] = offset;
}

static ft_focus_sweep_verdict ask_for_the_first_crops(
  const ft_focus_sweep* sweep) {
  ft_focus_sweep_verdict verdict = {0};
  int64_t half_span =
    (FT_FOCUS_SWEEP_FIRST_CROPS / 2) * sweep->crop_spacing_steps;
  int64_t centre = 0;
  if(centre + half_span > sweep->highest_motor_offset_steps)
    centre = sweep->highest_motor_offset_steps - half_span;
  if(centre - half_span < sweep->lowest_motor_offset_steps)
    centre = sweep->lowest_motor_offset_steps + half_span;
  for(int64_t k = 0; k < FT_FOCUS_SWEEP_FIRST_CROPS; k++) {
    ask_for_crop_unless_out_of_reach_or_measured(
      sweep, centre - half_span + k * sweep->crop_spacing_steps, &verdict);
  }
  if(verdict.next_count == 0) verdict.outcome = FT_FOCUS_SWEEP_OUT_OF_REACH;
  return verdict;
}

static double fit_peak_through_the_crops_around(const ft_focus_sweep* sweep,
                                                uint32_t top) {
  double centre = (double)sweep->ascending_offsets_steps[top];
  double spacing = (double)sweep->crop_spacing_steps;
  double n = 0, x1 = 0, x2 = 0, x3 = 0, x4 = 0, y0 = 0, y1 = 0, y2 = 0;
  for(uint32_t i = 0; i < sweep->crop_count; i++) {
    double x = ((double)sweep->ascending_offsets_steps[i] - centre) / spacing;
    if(fabs(x) > 1 || !(sweep->scores[i] > 0)) continue;
    double y = log(sweep->scores[i] / sweep->scores[top]);
    n += 1;
    x1 += x;
    x2 += x * x;
    x3 += x * x * x;
    x4 += x * x * x * x;
    y0 += y;
    y1 += x * y;
    y2 += x * x * y;
  }
  double xx = x2 - x1 * x1 / n, xq = x3 - x1 * x2 / n, qq = x4 - x2 * x2 / n;
  double xy = y1 - x1 * y0 / n, qy = y2 - x2 * y0 / n;
  double determinant = xx * qq - xq * xq;
  double curvature = (xx * qy - xq * xy) / determinant;
  double slope = (qq * xy - xq * qy) / determinant;
  double peak = -slope / (2 * curvature);
  bool is_a_peak_between_its_neighbours = curvature < 0 && fabs(peak) <= 1;
  return is_a_peak_between_its_neighbours ? centre + peak * spacing : centre;
}

ft_focus_sweep_verdict ft_judge_focus_sweep(const ft_focus_sweep* sweep) {
  if(sweep->crop_count == 0) return ask_for_the_first_crops(sweep);
  ft_focus_sweep_verdict verdict = {0};
  uint32_t top = 0, bottom = 0;
  for(uint32_t i = 1; i < sweep->crop_count; i++) {
    if(sweep->scores[i] > sweep->scores[top]) top = i;
    if(sweep->scores[i] < sweep->scores[bottom]) bottom = i;
  }
  double top_score = sweep->scores[top];
  if(top_score < CLEAR_RISE_MIN_SCORE ||
     (top_score - sweep->scores[bottom]) / top_score < CLEAR_RISE_MIN_SHARE) {
    verdict.outcome = FT_FOCUS_SWEEP_NO_TEXTURE;
    return verdict;
  }
  int64_t top_offset = sweep->ascending_offsets_steps[top];
  if(top == 0 || top == sweep->crop_count - 1) {
    int64_t outward =
      top == 0 ? -sweep->crop_spacing_steps : sweep->crop_spacing_steps;
    for(int64_t k = 1; k <= CROPS_PER_EXTENSION; k++) {
      ask_for_crop_unless_out_of_reach_or_measured(
        sweep, top_offset + k * outward, &verdict);
    }
    if(verdict.next_count == 0) verdict.outcome = FT_FOCUS_SWEEP_OUT_OF_REACH;
    return verdict;
  }
  int64_t fine = sweep->crop_spacing_steps / FINE_CROPS_PER_SPACING;
  bool is_measured_finely =
    sweep->ascending_offsets_steps[top + 1] - top_offset <= fine &&
    top_offset - sweep->ascending_offsets_steps[top - 1] <= fine;
  if(is_measured_finely == false) {
    for(int64_t k = -FINE_CROPS_PER_SIDE; k <= FINE_CROPS_PER_SIDE; k++) {
      ask_for_crop_unless_out_of_reach_or_measured(sweep, top_offset + k * fine,
                                                   &verdict);
    }
    if(verdict.next_count > 0) return verdict;
  }
  verdict.outcome = FT_FOCUS_SWEEP_FOUND;
  verdict.peak_steps = fit_peak_through_the_crops_around(sweep, top);
  return verdict;
}

static double interpolate_peak(
  const double peaks_steps[FT_FOCUS_SWEEP_SCALE_COUNT], double scale_ppi) {
  const double* scales = FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI;
  if(scale_ppi <= scales[0]) return peaks_steps[0];
  for(uint32_t i = 1; i < FT_FOCUS_SWEEP_SCALE_COUNT; i++) {
    if(scale_ppi > scales[i]) continue;
    return peaks_steps[i - 1] + (scale_ppi - scales[i - 1]) /
                                  (scales[i] - scales[i - 1]) *
                                  (peaks_steps[i] - peaks_steps[i - 1]);
  }
  return peaks_steps[FT_FOCUS_SWEEP_SCALE_COUNT - 1];
}

int32_t ft_correct_lens(ft_lens* lens,
                        const double peaks_steps[FT_FOCUS_SWEEP_SCALE_COUNT],
                        ft_err* error) {
  ft_lens corrected = *lens;
  uint32_t old = 0, measured = 0, count = 0;
  while(old < lens->correction_count || measured < FT_FOCUS_SWEEP_SCALE_COUNT) {
    double old_scale =
      old < lens->correction_count ? lens->correction_scale_ppi[old] : INFINITY;
    double measured_scale = measured < FT_FOCUS_SWEEP_SCALE_COUNT
                              ? FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[measured]
                              : INFINITY;
    double scale = old_scale < measured_scale ? old_scale : measured_scale;
    if(old_scale == scale) old++;
    if(measured_scale == scale) measured++;
    double steps = ft_get_lens_correction(lens, scale) +
                   interpolate_peak(peaks_steps, scale);
    if(count == FT_LENS_CORRECTION_MAX)
      return ft_fail(error, "determine focus: too many corrections");
    if(!(fabs(steps) <= LARGEST_CORRECTION_STEPS))
      return ft_fail(error, "determine focus: correction out of range");
    corrected.correction_scale_ppi[count] = scale;
    corrected.correction_tandem_steps[count] = steps;
    count++;
  }
  corrected.correction_count = count;
  *lens = corrected;
  return 0;
}

size_t ft_write_lens(const ft_lens* lens, char* text, size_t capacity) {
  size_t length = ft_format(
    text, capacity, "film = %.17g\nw = %.17g\nfl = %.17g\n", lens->film_steps,
    lens->image_distance_offset_steps, lens->focal_length_steps);
  if(length < capacity && lens->ccd_focal_length_steps_or_0_same_as_lens > 0) {
    length += ft_format(text + length, capacity - length, "flc = %.17g\n",
                        lens->ccd_focal_length_steps_or_0_same_as_lens);
  }
  if(length < capacity) {
    length += ft_format(text + length, capacity - length, "p = %.17g\n",
                        lens->pixel_pitch_inches);
  }
  for(uint32_t i = 0; i < lens->correction_count && length < capacity; i++) {
    length += ft_format(
      text + length, capacity - length, "correct = %.17g %.17g\n",
      lens->correction_scale_ppi[i], lens->correction_tandem_steps[i]);
  }
  if(lens->ccd_centre_pixel != FT_DEFAULT_CCD_CENTRE_PIXEL &&
     length < capacity) {
    length += ft_format(text + length, capacity - length, "slot = %d 0 0 %d\n",
                        FT_MOTOR_POSITIONS_CCD_CENTRE_SLOT,
                        (int)lens->ccd_centre_pixel);
  }
  return length;
}
