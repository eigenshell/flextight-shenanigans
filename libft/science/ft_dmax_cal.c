/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dmax_cal.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_noise_model.h"

/* scales closer than this are the same scale */
#define SCALE_TOLERANCE 1e-6

/* The mean of one channel's values on one line. */
static double get_channel_mean(const uint16_t* calibration, uint32_t line,
                               uint32_t pixels, uint32_t channel) {
  size_t values_per_line = (size_t)pixels * 3;
  const uint16_t* values = calibration + line * values_per_line;
  double sum = 0;
  for(size_t index = channel; index < values_per_line; index += 3) {
    sum += values[index];
  }
  return sum / pixels;
}

/* Classify each line (ft_classify_calibration_lines), except that a dark
 * line after the first white one is neither: the lamp going out. Counts
 * the dark and white lines. */
static void classify_lines(const uint16_t* calibration, uint32_t lines,
                           uint32_t pixels, uint8_t* uses, uint32_t* dark_count,
                           uint32_t* white_count) {
  ft_classify_calibration_lines(calibration, lines, pixels, uses);
  bool seen_white = false;
  *dark_count = 0;
  *white_count = 0;
  for(uint32_t line = 0; line < lines; line++) {
    if(uses[line] == FT_CALIBRATION_DARK && seen_white) {
      uses[line] = FT_CALIBRATION_NEITHER;
    }
    if(uses[line] == FT_CALIBRATION_DARK) (*dark_count)++;
    if(uses[line] == FT_CALIBRATION_WHITE) {
      (*white_count)++;
      seen_white = true;
    }
  }
}

/* Count the white values at the ADC's top. */
static uint32_t count_clipped(const uint16_t* calibration, uint32_t lines,
                              uint32_t pixels, const uint8_t* uses) {
  size_t values_per_line = (size_t)pixels * 3;
  uint32_t clipped = 0;
  for(uint32_t line = 0; line < lines; line++) {
    if(uses[line] != FT_CALIBRATION_WHITE) continue;
    for(size_t index = 0; index < values_per_line; index++) {
      if(calibration[line * values_per_line + index] >= FT_RAW_MAX) clipped++;
    }
  }
  return clipped;
}

/* Measure one channel's dark, span and sigma. Returns false when it has
 * no span or no noise. */
static bool measure_channel(const uint16_t* calibration, uint32_t lines,
                            uint32_t pixels, const uint8_t* uses,
                            uint32_t dark_count, uint32_t white_count,
                            uint32_t channel, ft_dmax_measure* measure) {
  size_t values_per_line = (size_t)pixels * 3;
  /* each dark line's mean less the mean of all of them: its drift */
  double offsets[FT_NOISE_MAX_LINES];
  double dark_lines_mean = 0;
  for(uint32_t line = 0; line < lines; line++) {
    offsets[line] = 0;
    if(uses[line] != FT_CALIBRATION_DARK) continue;
    offsets[line] = get_channel_mean(calibration, line, pixels, channel);
    dark_lines_mean += offsets[line];
  }
  dark_lines_mean /= dark_count;
  for(uint32_t line = 0; line < lines; line++) {
    if(uses[line] == FT_CALIBRATION_DARK) offsets[line] -= dark_lines_mean;
  }

  double dark_sum = 0;
  double span_sum = 0;
  double variance_sum = 0;
  for(uint32_t pixel = 0; pixel < pixels; pixel++) {
    size_t at = (size_t)pixel * 3 + channel;
    double dark = 0;
    double white = 0;
    for(uint32_t line = 0; line < lines; line++) {
      double value = calibration[line * values_per_line + at];
      if(uses[line] == FT_CALIBRATION_DARK) dark += value;
      if(uses[line] == FT_CALIBRATION_WHITE) white += value;
    }
    dark /= dark_count;
    white /= white_count;
    /* about the pixel's own mean and the line's own offset */
    double variance = 0;
    for(uint32_t line = 0; line < lines; line++) {
      if(uses[line] != FT_CALIBRATION_DARK) continue;
      double deviation =
        calibration[line * values_per_line + at] - dark - offsets[line];
      variance += deviation * deviation;
    }
    variance /= dark_count - 1;
    dark_sum += dark;
    span_sum += white - dark;
    variance_sum += variance;
  }
  double span = span_sum / pixels;
  double sigma = sqrt(variance_sum / pixels);
  /* also false for NAN */
  if(!(span >= 1) || !(sigma > 0)) return false;
  measure->dark[channel] = dark_sum / pixels;
  measure->span[channel] = span;
  measure->sigma[channel] = sigma;
  measure->dmax[channel] = log10(span / sigma);
  return true;
}

int32_t ft_measure_dmax(const uint16_t* calibration, uint32_t lines,
                        uint32_t pixels, double scale_ppi,
                        ft_dmax_measure* measure, ft_err* error) {
  if(lines < 1 || pixels < 1 || lines > FT_NOISE_MAX_LINES) {
    return ft_fail(error, "dmax: %u calibration lines of %u pixels",
                   (unsigned)lines, (unsigned)pixels);
  }
  if(isfinite(scale_ppi) == false || !(scale_ppi > 0)) {
    return ft_fail(error, "dmax: scale %g", scale_ppi);
  }
  uint8_t uses[FT_NOISE_MAX_LINES];
  uint32_t dark_count = 0;
  uint32_t white_count = 0;
  classify_lines(calibration, lines, pixels, uses, &dark_count, &white_count);
  if(dark_count < FT_NOISE_MIN_DARK || white_count < FT_NOISE_MIN_WHITE) {
    return ft_fail(error, "dmax: %u dark / %u white lines (need %d / %d)",
                   (unsigned)dark_count, (unsigned)white_count,
                   FT_NOISE_MIN_DARK, FT_NOISE_MIN_WHITE);
  }
  uint32_t clipped = count_clipped(calibration, lines, pixels, uses);
  if(clipped > 0) {
    return ft_fail(error, "dmax: %u white values clipped at %d",
                   (unsigned)clipped, FT_RAW_MAX);
  }

  ft_dmax_measure result;
  memset(&result, 0, sizeof result);
  result.scale_ppi = scale_ppi;
  result.dark_lines = dark_count;
  result.white_lines = white_count;
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(measure_channel(calibration, lines, pixels, uses, dark_count,
                       white_count, channel, &result) == false) {
      return ft_fail(error, "dmax: channel %u has no span or no noise",
                     (unsigned)channel);
    }
  }
  double lowest_sigma =
    fmin(result.sigma[0], fmin(result.sigma[1], result.sigma[2]));
  double highest_sigma =
    fmax(result.sigma[0], fmax(result.sigma[1], result.sigma[2]));
  if(highest_sigma > FT_DMAX_SIGMA_RATIO_MAX * lowest_sigma) {
    return ft_fail(error,
                   "dmax: dark lines not clean (sigma %.2f / %.2f / %.2f)",
                   result.sigma[0], result.sigma[1], result.sigma[2]);
  }
  *measure = result;
  return 0;
}

void ft_put_dmax_measure(ft_dmax_table* table, const ft_dmax_measure* measure) {
  /* take out the row at the same scale, keeping the order */
  uint32_t kept = 0;
  for(uint32_t index = 0; index < table->count; index++) {
    double scale_ppi = table->rows[index].scale_ppi;
    if(fabs(scale_ppi - measure->scale_ppi) <= SCALE_TOLERANCE) continue;
    table->rows[kept] = table->rows[index];
    kept++;
  }
  table->count = kept;
  /* full: the oldest row goes */
  if(table->count == FT_DMAX_TABLE_MAX) {
    memmove(&table->rows[0], &table->rows[1],
            (FT_DMAX_TABLE_MAX - 1) * sizeof table->rows[0]);
    table->count--;
  }
  table->rows[table->count] = *measure;
  table->count++;
}
