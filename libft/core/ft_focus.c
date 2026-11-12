/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* slack when comparing a scale with its limits */
#define SCALE_TOLERANCE 1e-6
/* the lowest ppi crop scans */
#define MIN_PPI 525.0
/* a position past this is nonsense, not a motor step */
#define POSITION_LIMIT_STEPS 2e9

/* The bins the scanner reads with, largest first. */
static const int32_t BINS_LARGEST_FIRST[] = {12, 6, 4, 3, 2, 1};
#define BIN_COUNT (sizeof BINS_LARGEST_FIRST / sizeof BINS_LARGEST_FIRST[0])

/* The curve: eight focus brackets 2026-10-12 (3807..6230). The
 * correction: the focus survey's tandem peaks (frame 6 centre) less its
 * 6300 peak, 0 from 3000 up (within the film's height there). */
const ft_lens ft_lens_default = {
  .film_steps = 1468601.0,
  .gap_offset_steps = 268105.0,
  .focal_length_steps = 317836.0,
  .pixel_pitch_inches = 3.4799e-4,
  .correction_count = 5,
  .correction_scale_ppi = {1200, 1500, 2000, 3000, 6300},
  .correction_offset_steps = {-11278, -4778, -1358, 0, 0},
};

static bool is_scale_in_range(double scale_ppi) {
  return scale_ppi >= FT_SCALE_MIN_PPI - SCALE_TOLERANCE &&
         scale_ppi <= FT_SCALE_MAX_PPI + SCALE_TOLERANCE;
}

double ft_get_lens_correction(const ft_lens* lens, double scale_ppi) {
  uint32_t count = lens->correction_count;
  const double* scales = lens->correction_scale_ppi;
  const double* offsets = lens->correction_offset_steps;
  if(count < 1 || count > FT_LENS_CORRECTION_MAX) return 0;
  /* held flat before the first point */
  if(scale_ppi <= scales[0]) return offsets[0];
  for(uint32_t index = 1; index < count; index++) {
    if(scale_ppi <= scales[index]) {
      /* linear between the point below and this one */
      double below = scales[index - 1];
      double above = scales[index];
      return offsets[index - 1] + (scale_ppi - below) /
                                    (above - below) *
                                    (offsets[index] - offsets[index - 1]);
    }
  }
  /* held flat past the last point */
  return offsets[count - 1];
}

double ft_estimate_depth_of_field95(const ft_lens* lens, double scale_ppi,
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
  if(ppi < MIN_PPI || bin < 0) return false;
  return is_scale_in_range(ppi * bin);
}

/* the lens values the curve needs are finite and positive */
static bool is_lens_plausible(const ft_lens* lens) {
  return isfinite(lens->pixel_pitch_inches) &&
         lens->pixel_pitch_inches > 0 &&
         isfinite(lens->focal_length_steps) &&
         lens->focal_length_steps > 0 &&
         isfinite(lens->film_steps) &&
         lens->film_steps > 0 &&
         isfinite(lens->gap_offset_steps);
}

static bool is_position_valid(double position_steps) {
  return isfinite(position_steps) &&
         position_steps >= 0 &&
         position_steps <= POSITION_LIMIT_STEPS;
}

int32_t ft_find_optics_positions(const ft_lens* lens, double scale_ppi,
                                 int64_t* ccd_steps, int64_t* lens_steps) {
  /* written as "not in range" so that NaN is refused too */
  if(is_scale_in_range(scale_ppi) == false) return -1;
  if(is_lens_plausible(lens) == false) return -1;

  double magnification = lens->pixel_pitch_inches * scale_ppi;
  double object_distance = lens->focal_length_steps * (1 + 1 / magnification);
  double image_distance = lens->focal_length_steps * (1 + magnification);
  double lens_position = lens->film_steps -
                         object_distance +
                         ft_get_lens_correction(lens, scale_ppi);
  double ccd_position = lens_position + lens->gap_offset_steps - image_distance;
  if(is_position_valid(lens_position) == false) return -1;
  if(is_position_valid(ccd_position) == false) return -1;

  /* round to the nearest step; both are >= 0 here */
  *lens_steps = (int64_t)(lens_position + 0.5);
  *ccd_steps = (int64_t)(ccd_position + 0.5);
  return 0;
}

int32_t ft_find_focused_optics_positions(const ft_lens* lens, double scale_ppi,
                                         int64_t offset_steps,
                                         int64_t* ccd_steps,
                                         int64_t* lens_steps) {
  int64_t curve_ccd_steps;
  int64_t curve_lens_steps;
  if(ft_find_optics_positions(lens, scale_ppi, &curve_ccd_steps,
                              &curve_lens_steps) != 0) {
    return -1;
  }
  *ccd_steps = curve_ccd_steps + offset_steps;
  *lens_steps = curve_lens_steps + offset_steps;
  return 0;
}

bool ft_are_positions_safe(int64_t ccd_steps, int64_t lens_steps) {
  return ccd_steps >= FT_CCD_MIN_STEPS &&
         ccd_steps <= FT_CCD_MAX_STEPS &&
         lens_steps >= FT_LENS_MIN_STEPS &&
         lens_steps <= FT_LENS_MAX_STEPS &&
         lens_steps - ccd_steps >= FT_GAP_MIN_STEPS;
}

ft_peak_result ft_find_peak(const int64_t* x, const double* y, uint32_t count,
                            double* peak) {
  if(count < 3) return FT_PEAK_NONE;
  for(uint32_t index = 0; index < count; index++) {
    if(isfinite(y[index]) == false) return FT_PEAK_NONE;
  }
  uint32_t top = 0;
  for(uint32_t index = 1; index < count; index++) {
    if(y[index] > y[top]) top = index;
  }
  if(top == 0 || top == count - 1) {
    *peak = (double)x[top];
    return FT_PEAK_AT_END;
  }

  /* the parabola through the top and its two neighbours */
  double x0 = (double)x[top - 1];
  double x1 = (double)x[top];
  double x2 = (double)x[top + 1];
  double y0 = y[top - 1];
  double y1 = y[top];
  double y2 = y[top + 1];
  double numerator =
    (x1 - x0) * (x1 - x0) * (y1 - y2) - (x1 - x2) * (x1 - x2) * (y1 - y0);
  double denominator = (x1 - x0) * (y1 - y2) - (x1 - x2) * (y1 - y0);
  *peak = denominator != 0 ? x1 - 0.5 * numerator / denominator : x1;
  return FT_PEAK_FOUND;
}

ft_focus_mode ft_decide_focus_mode(const int64_t offsets[3], int64_t* shift) {
  double mean = (offsets[0] + offsets[1] + offsets[2]) / 3.0;
  /* round half away from zero */
  *shift = (int64_t)(mean < 0 ? mean - 0.5 : mean + 0.5);
  for(uint32_t index = 0; index < 3; index++) {
    if(fabs(offsets[index] - mean) > FT_FOCUS_MARGIN_STEPS) {
      return FT_FOCUS_PER_FRAME;
    }
  }
  return FT_FOCUS_SHIFTED;
}

/* The fit works on parameters of similar size, so the solver stays
 * accurate: film, gap offset and focal length in millions of steps,
 * pixel pitch x 1e4. */
enum { FIT_FILM, FIT_GAP_OFFSET, FIT_FOCAL_LENGTH, FIT_PIXEL_PITCH };
#define FIT_PARAMETER_COUNT 4
#define STEPS_SCALE 1e6
#define PITCH_SCALE 1e4

/* The curve's CCD and lens positions at scale_ppi for fit parameters. */
static void predict_positions(const double parameters[FIT_PARAMETER_COUNT],
                              double scale_ppi, double* ccd_position,
                              double* lens_position) {
  double magnification = parameters[FIT_PIXEL_PITCH] / PITCH_SCALE * scale_ppi;
  double focal_length = parameters[FIT_FOCAL_LENGTH] * STEPS_SCALE;
  double object_distance = focal_length * (1 + 1 / magnification);
  double image_distance = focal_length * (1 + magnification);
  double lens = parameters[FIT_FILM] * STEPS_SCALE - object_distance;
  *lens_position = lens;
  *ccd_position =
    lens + parameters[FIT_GAP_OFFSET] * STEPS_SCALE - image_distance;
}

/* the sum of squared CCD and lens residuals over all points */
static double compute_fit_cost(const double parameters[FIT_PARAMETER_COUNT],
                               const double* scale_ppi,
                               const int64_t* ccd_steps,
                               const int64_t* lens_steps, uint32_t count) {
  double cost = 0;
  for(uint32_t index = 0; index < count; index++) {
    double ccd_position;
    double lens_position;
    predict_positions(parameters, scale_ppi[index], &ccd_position,
                      &lens_position);
    double ccd_residual = ccd_position - ccd_steps[index];
    double lens_residual = lens_position - lens_steps[index];
    cost += ccd_residual * ccd_residual + lens_residual * lens_residual;
  }
  return cost;
}

/* Solve matrix x = vector for a 4x4 matrix by Gaussian elimination with
 * partial pivoting. matrix and vector are overwritten. Returns false
 * when the matrix is singular. */
static bool solve_4x4(double matrix[4][4], double vector[4],
                      double solution[4]) {
  for(uint32_t column = 0; column < 4; column++) {
    /* the pivot: the row with the largest value in this column */
    uint32_t pivot = column;
    for(uint32_t row = column + 1; row < 4; row++) {
      if(fabs(matrix[row][column]) > fabs(matrix[pivot][column])) pivot = row;
    }
    if(fabs(matrix[pivot][column]) < 1e-300) return false;

    /* swap the pivot row into place */
    for(uint32_t index = 0; index < 4; index++) {
      double swap = matrix[column][index];
      matrix[column][index] = matrix[pivot][index];
      matrix[pivot][index] = swap;
    }
    double swap = vector[column];
    vector[column] = vector[pivot];
    vector[pivot] = swap;

    /* clear this column below the pivot */
    for(uint32_t row = column + 1; row < 4; row++) {
      double factor = matrix[row][column] / matrix[column][column];
      for(uint32_t index = column; index < 4; index++) {
        matrix[row][index] -= factor * matrix[column][index];
      }
      vector[row] -= factor * vector[column];
    }
  }

  /* back substitution, from the last row up */
  for(uint32_t step = 0; step < 4; step++) {
    uint32_t row = 3 - step;
    double sum = vector[row];
    for(uint32_t index = row + 1; index < 4; index++) {
      sum -= matrix[row][index] * solution[index];
    }
    solution[row] = sum / matrix[row][row];
  }
  return true;
}

int32_t ft_fit_lens(const double* scale_ppi, const int64_t* ccd_steps,
                    const int64_t* lens_steps, uint32_t count, ft_lens* lens,
                    double* rms_ccd_steps, double* rms_lens_steps) {
  /* the most Levenberg-Marquardt iterations */
  const uint32_t MAX_ITERATIONS = 200;
  /* the step used for the numeric derivatives */
  const double DERIVATIVE_STEP = 1e-6;

  if(count < 4) return -1;
  for(uint32_t index = 0; index < count; index++) {
    if(isfinite(scale_ppi[index]) == false || !(scale_ppi[index] > 0)) {
      return -1;
    }
  }
  bool is_start_valid = isfinite(lens->film_steps) &&
                        isfinite(lens->gap_offset_steps) &&
                        isfinite(lens->focal_length_steps) &&
                        isfinite(lens->pixel_pitch_inches) &&
                        lens->focal_length_steps > 0 &&
                        lens->pixel_pitch_inches > 0;
  if(is_start_valid == false) return -1;

  double parameters[FIT_PARAMETER_COUNT];
  parameters[FIT_FILM] = lens->film_steps / STEPS_SCALE;
  parameters[FIT_GAP_OFFSET] = lens->gap_offset_steps / STEPS_SCALE;
  parameters[FIT_FOCAL_LENGTH] = lens->focal_length_steps / STEPS_SCALE;
  parameters[FIT_PIXEL_PITCH] = lens->pixel_pitch_inches * PITCH_SCALE;
  double cost =
    compute_fit_cost(parameters, scale_ppi, ccd_steps, lens_steps, count);
  if(isfinite(cost) == false) return -1;

  /* Levenberg-Marquardt: damping blends Gauss-Newton (small) with
   * gradient descent (large); it shrinks after a good step and grows
   * after a bad one */
  double damping = 1e-3;
  bool has_stepped = false;
  for(uint32_t iteration = 0; iteration < MAX_ITERATIONS; iteration++) {
    /* the normal equations J^T J step = J^T r */
    double jacobian_square[4][4] = {{0}};
    double jacobian_residual[4] = {0};
    for(uint32_t index = 0; index < count; index++) {
      double ccd_position;
      double lens_position;
      predict_positions(parameters, scale_ppi[index], &ccd_position,
                        &lens_position);
      double residuals[2] = {ccd_position - ccd_steps[index],
                             lens_position - lens_steps[index]};
      /* jacobian[r][k]: how residual r changes with parameter k */
      double jacobian[2][4];
      for(uint32_t parameter = 0; parameter < 4; parameter++) {
        double moved[FIT_PARAMETER_COUNT];
        memcpy(moved, parameters, sizeof moved);
        moved[parameter] += DERIVATIVE_STEP;
        double moved_ccd;
        double moved_lens;
        predict_positions(moved, scale_ppi[index], &moved_ccd, &moved_lens);
        jacobian[0][parameter] = (moved_ccd - ccd_position) / DERIVATIVE_STEP;
        jacobian[1][parameter] = (moved_lens - lens_position) / DERIVATIVE_STEP;
      }
      for(uint32_t residual = 0; residual < 2; residual++) {
        for(uint32_t row = 0; row < 4; row++) {
          jacobian_residual[row] +=
            jacobian[residual][row] * residuals[residual];
          for(uint32_t column = 0; column < 4; column++) {
            jacobian_square[row][column] +=
              jacobian[residual][row] * jacobian[residual][column];
          }
        }
      }
    }
    for(uint32_t row = 0; row < 4; row++) {
      jacobian_square[row][row] *= 1 + damping;
    }

    double step[4];
    if(solve_4x4(jacobian_square, jacobian_residual, step) == false) {
      if(has_stepped == false) return -1;
      break;
    }
    double candidate[FIT_PARAMETER_COUNT];
    for(uint32_t parameter = 0; parameter < 4; parameter++) {
      candidate[parameter] = parameters[parameter] - step[parameter];
    }
    double candidate_cost =
      compute_fit_cost(candidate, scale_ppi, ccd_steps, lens_steps, count);
    if(candidate_cost < cost) {
      bool is_converged = cost - candidate_cost < 1e-12 * cost;
      memcpy(parameters, candidate, sizeof parameters);
      cost = candidate_cost;
      has_stepped = true;
      damping *= 0.3;
      if(is_converged) break;
    } else {
      damping *= 10;
      if(damping > 1e10) break;
    }
  }

  /* the fit has no correction table: every other field stays zero */
  ft_lens fitted = {0};
  fitted.film_steps = parameters[FIT_FILM] * STEPS_SCALE;
  fitted.gap_offset_steps = parameters[FIT_GAP_OFFSET] * STEPS_SCALE;
  fitted.focal_length_steps = parameters[FIT_FOCAL_LENGTH] * STEPS_SCALE;
  fitted.pixel_pitch_inches = parameters[FIT_PIXEL_PITCH] / PITCH_SCALE;
  bool is_fit_valid = isfinite(cost) &&
                      isfinite(fitted.film_steps) &&
                      isfinite(fitted.gap_offset_steps) &&
                      isfinite(fitted.focal_length_steps) &&
                      isfinite(fitted.pixel_pitch_inches) &&
                      fitted.focal_length_steps > 0 &&
                      fitted.pixel_pitch_inches > 0 &&
                      fitted.film_steps > fitted.gap_offset_steps;
  if(is_fit_valid == false) return -1;

  double ccd_square_sum = 0;
  double lens_square_sum = 0;
  for(uint32_t index = 0; index < count; index++) {
    double ccd_position;
    double lens_position;
    predict_positions(parameters, scale_ppi[index], &ccd_position,
                      &lens_position);
    ccd_square_sum +=
      (ccd_position - ccd_steps[index]) * (ccd_position - ccd_steps[index]);
    lens_square_sum +=
      (lens_position - lens_steps[index]) * (lens_position - lens_steps[index]);
  }
  *lens = fitted;
  *rms_ccd_steps = sqrt(ccd_square_sum / count);
  *rms_lens_steps = sqrt(lens_square_sum / count);
  return 0;
}

void ft_get_lens_at(const ft_lens* l, double M, double* c, double* o) {
  double m = l->pixel_pitch_inches * M;
  double u = l->focal_length_steps * (1 + 1 / m),
         v = l->focal_length_steps * (1 + m);
  *o = l->film_steps - u;
  *c = *o + l->gap_offset_steps - v;
}
