/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_noise_model.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_calib.h"
#include "ft_stats.h"

#define DARK_LINE_TOLERANCE_AT_LEAST_DN 1.0
#define DARK_LINE_TOLERANCE_SIGMAS 6.0
#define SIGMA_PER_MEDIAN_DEVIATION 1.4826
#define ONE_DN_STEP_QUANTISATION_FLOOR_DN2 0.25

static double get_line_mean(const uint16_t* calibration, size_t line,
                            size_t values_per_line) {
  double sum = 0;
  for(size_t index = 0; index < values_per_line; index++) {
    sum += calibration[line * values_per_line + index];
  }
  return sum / values_per_line;
}

static float get_median(float* values_reordered, uint32_t count_at_least_1) {
  return ft_select_kth_float(values_reordered, count_at_least_1,
                             count_at_least_1 / 2);
}

static void keep_only_dark_lines_near_their_median(const uint16_t* calibration,
                                                   uint32_t lines,
                                                   size_t values_per_line,
                                                   double darkest_line_mean,
                                                   float* scratch_one_per_line,
                                                   uint8_t* line_classes) {
  float* above_darkest_dn = scratch_one_per_line;
  uint32_t count = 0;
  for(uint32_t line = 0; line < lines; line++) {
    if(line_classes[line] != FT_CALIBRATION_DARK) continue;
    double mean = get_line_mean(calibration, line, values_per_line);
    above_darkest_dn[count] = (float)(mean - darkest_line_mean);
    count++;
  }
  if(count == 0) return;
  float median_above_darkest_dn = get_median(above_darkest_dn, count);
  float* from_median_dn = scratch_one_per_line;
  for(uint32_t index = 0; index < count; index++) {
    from_median_dn[index] =
      fabsf(above_darkest_dn[index] - median_above_darkest_dn);
  }
  double sigma_dn =
    SIGMA_PER_MEDIAN_DEVIATION * get_median(from_median_dn, count);
  double tolerance_dn = fmax(DARK_LINE_TOLERANCE_AT_LEAST_DN,
                             DARK_LINE_TOLERANCE_SIGMAS * sigma_dn);
  double median_dn = darkest_line_mean + median_above_darkest_dn;
  for(uint32_t line = 0; line < lines; line++) {
    if(line_classes[line] != FT_CALIBRATION_DARK) continue;
    double mean = get_line_mean(calibration, line, values_per_line);
    if(fabs(mean - median_dn) > tolerance_dn) {
      line_classes[line] = FT_CALIBRATION_NEITHER;
    }
  }
}

void ft_classify_calibration_lines(const uint16_t* calibration_raw,
                                   uint32_t lines, uint32_t pixels,
                                   float* scratch_one_per_line,
                                   uint8_t* line_classes_out) {
  size_t values_per_line = (size_t)pixels * 3;
  double darkest = 0;
  double brightest = 0;
  for(uint32_t line = 0; line < lines; line++) {
    double mean = get_line_mean(calibration_raw, line, values_per_line);
    if(line == 0 || mean < darkest) darkest = mean;
    if(line == 0 || mean > brightest) brightest = mean;
  }
  double band =
    FT_CALIBRATION_LEVEL_TOLERANCE_SHARE_OF_RANGE * (brightest - darkest);
  for(uint32_t line = 0; line < lines; line++) {
    double mean = get_line_mean(calibration_raw, line, values_per_line);
    if(mean < darkest + band) {
      line_classes_out[line] = FT_CALIBRATION_DARK;
    } else if(mean > brightest - band) {
      line_classes_out[line] = FT_CALIBRATION_WHITE;
    } else {
      line_classes_out[line] = FT_CALIBRATION_NEITHER;
    }
  }
  keep_only_dark_lines_near_their_median(
    calibration_raw, lines, values_per_line, darkest, scratch_one_per_line,
    line_classes_out);
}

ft_noise_result ft_measure_noise_profile(const uint16_t* calibration_raw,
                                         uint32_t lines, uint32_t pixels,
                                         double variance_slope_offset_rgb[6],
                                         ft_err* error) {
  const uint16_t* calibration = calibration_raw;
  uint8_t classes[FT_NOISE_MAX_CALIBRATION_LINES];
  float scratch[FT_NOISE_MAX_CALIBRATION_LINES];
  double offsets_from_class_mean[FT_NOISE_MAX_CALIBRATION_LINES][3];
  size_t values_per_line = (size_t)pixels * 3;
  bool was_clamped = false;

  if(lines < 1 || pixels < 1 || lines > FT_NOISE_MAX_CALIBRATION_LINES) {
    ft_fail(error, "noise profile: %u calibration lines", (unsigned)lines);
    return FT_NOISE_NONE;
  }
  ft_classify_calibration_lines(calibration, lines, pixels, scratch, classes);
  uint32_t dark_count = 0;
  uint32_t white_count = 0;
  for(uint32_t line = 0; line < lines; line++) {
    if(classes[line] == FT_CALIBRATION_DARK) dark_count++;
    if(classes[line] == FT_CALIBRATION_WHITE) white_count++;
  }
  if(dark_count < FT_NOISE_MIN_DARK_LINES ||
     white_count < FT_NOISE_MIN_WHITE_LINES) {
    ft_fail(error, "noise profile: %u dark / %u white lines (need %d / %d)",
            (unsigned)dark_count, (unsigned)white_count,
            FT_NOISE_MIN_DARK_LINES, FT_NOISE_MIN_WHITE_LINES);
    return FT_NOISE_NONE;
  }

  for(uint32_t channel = 0; channel < 3; channel++) {
    double class_means[2] = {0, 0};
    for(uint32_t line = 0; line < lines; line++) {
      offsets_from_class_mean[line][channel] = 0;
      if(classes[line] == FT_CALIBRATION_NEITHER) continue;
      for(size_t index = channel; index < values_per_line; index += 3) {
        offsets_from_class_mean[line][channel] +=
          calibration[line * values_per_line + index];
      }
      offsets_from_class_mean[line][channel] /= pixels;
      class_means[classes[line]] += offsets_from_class_mean[line][channel];
    }
    class_means[FT_CALIBRATION_DARK] /= dark_count;
    class_means[FT_CALIBRATION_WHITE] /= white_count;
    for(uint32_t line = 0; line < lines; line++) {
      if(classes[line] != FT_CALIBRATION_NEITHER) {
        offsets_from_class_mean[line][channel] -= class_means[classes[line]];
      }
    }
  }

  for(uint32_t channel = 0; channel < 3; channel++) {
    double read_variance = 0;
    double shot_variance_sum = 0;
    double span_sum_dn = 0;
    double mean_inverse_span = 0;
    double mean_inverse_span_squared = 0;
    for(uint32_t pixel = 0; pixel < pixels; pixel++) {
      size_t at = (size_t)pixel * 3 + channel;
      double means[2] = {0, 0};
      double variances[2] = {0, 0};
      for(uint32_t line = 0; line < lines; line++) {
        if(classes[line] != FT_CALIBRATION_NEITHER) {
          means[classes[line]] += calibration[line * values_per_line + at];
        }
      }
      means[FT_CALIBRATION_DARK] /= dark_count;
      means[FT_CALIBRATION_WHITE] /= white_count;
      for(uint32_t line = 0; line < lines; line++) {
        if(classes[line] == FT_CALIBRATION_NEITHER) continue;
        double deviation = calibration[line * values_per_line + at] -
                           means[classes[line]] -
                           offsets_from_class_mean[line][channel];
        variances[classes[line]] += deviation * deviation;
      }
      variances[FT_CALIBRATION_DARK] /= dark_count - 1;
      variances[FT_CALIBRATION_WHITE] /= white_count - 1;
      double span = means[FT_CALIBRATION_WHITE] - means[FT_CALIBRATION_DARK];
      if(!(span >= 1)) {
        ft_fail(error,
                "noise profile: channel %u pixel %u has no white-dark span",
                (unsigned)channel, (unsigned)pixel);
        return FT_NOISE_NONE;
      }
      read_variance += variances[FT_CALIBRATION_DARK];
      shot_variance_sum +=
        variances[FT_CALIBRATION_WHITE] - variances[FT_CALIBRATION_DARK];
      span_sum_dn += span;
      mean_inverse_span += 1 / span;
      mean_inverse_span_squared += 1 / (span * span);
    }
    read_variance /= pixels;
    mean_inverse_span /= pixels;
    mean_inverse_span_squared /= pixels;
    double gain_variance_dn_per_dn = shot_variance_sum / span_sum_dn;
    double slope = gain_variance_dn_per_dn * mean_inverse_span;
    double offset =
      read_variance * (1 + 1.0 / dark_count) * mean_inverse_span_squared;
    double offset_floor =
      ONE_DN_STEP_QUANTISATION_FLOOR_DN2 * mean_inverse_span_squared;
    if(isfinite(slope) == false || slope < 0) {
      slope = 0;
      was_clamped = true;
    }
    if(isfinite(offset) == false || offset < offset_floor) {
      offset = offset_floor;
      was_clamped = true;
    }
    variance_slope_offset_rgb[2 * channel] = slope;
    variance_slope_offset_rgb[2 * channel + 1] = offset;
  }
  if(was_clamped) {
    ft_fail(error,
            "noise profile: clamped (shot or read noise not measurable)");
    return FT_NOISE_CLAMPED;
  }
  return FT_NOISE_OK;
}
