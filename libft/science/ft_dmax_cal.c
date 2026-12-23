/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dmax_cal.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_noise_model.h"

#define SAME_SCALE_TOLERANCE_PPI 1e-6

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

static void classify_lines_with_dark_after_white_as_neither(
  const uint16_t* calibration, uint32_t lines, uint32_t pixels, uint8_t* uses,
  uint32_t* dark_count, uint32_t* white_count) {
  float scratch[FT_NOISE_MAX_CALIBRATION_LINES];
  ft_classify_calibration_lines(calibration, lines, pixels, scratch, uses);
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

static uint32_t count_clipped_white_values(const uint16_t* calibration,
                                           uint32_t lines, uint32_t pixels,
                                           const uint8_t* uses) {
  size_t values_per_line = (size_t)pixels * 3;
  uint32_t clipped = 0;
  for(uint32_t line = 0; line < lines; line++) {
    if(uses[line] != FT_CALIBRATION_WHITE) continue;
    for(size_t index = 0; index < values_per_line; index++) {
      if(calibration[line * values_per_line + index] >= FT_ADC_RAW_MAX)
        clipped++;
    }
  }
  return clipped;
}

static bool measure_channel(const uint16_t* calibration, uint32_t lines,
                            uint32_t pixels, const uint8_t* uses,
                            uint32_t dark_count, uint32_t white_count,
                            uint32_t channel, ft_dmax_measure* measure) {
  size_t values_per_line = (size_t)pixels * 3;
  double dark_line_drifts[FT_NOISE_MAX_CALIBRATION_LINES];
  double dark_lines_mean = 0;
  for(uint32_t line = 0; line < lines; line++) {
    dark_line_drifts[line] = 0;
    if(uses[line] != FT_CALIBRATION_DARK) continue;
    dark_line_drifts[line] =
      get_channel_mean(calibration, line, pixels, channel);
    dark_lines_mean += dark_line_drifts[line];
  }
  dark_lines_mean /= dark_count;
  for(uint32_t line = 0; line < lines; line++) {
    if(uses[line] == FT_CALIBRATION_DARK) {
      dark_line_drifts[line] -= dark_lines_mean;
    }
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
    double variance = 0;
    for(uint32_t line = 0; line < lines; line++) {
      if(uses[line] != FT_CALIBRATION_DARK) continue;
      double deviation = calibration[line * values_per_line + at] -
                         dark -
                         dark_line_drifts[line];
      variance += deviation * deviation;
    }
    variance /= dark_count - 1;
    dark_sum += dark;
    span_sum += white - dark;
    variance_sum += variance;
  }
  double span = span_sum / pixels;
  double sigma = sqrt(variance_sum / pixels);
  if(!(span >= 1) || !(sigma > 0)) return false;
  measure->mean_dark_dn[channel] = dark_sum / pixels;
  measure->mean_white_minus_dark_dn[channel] = span;
  measure->read_noise_sigma_dn[channel] = sigma;
  measure->dmax[channel] = log10(span / sigma);
  return true;
}

int32_t ft_measure_dmax(const uint16_t* calibration_raw, uint32_t lines,
                        uint32_t pixels, double optical_scale_ppi,
                        ft_dmax_measure* measure_out, ft_err* error) {
  const uint16_t* calibration = calibration_raw;
  double scale_ppi = optical_scale_ppi;
  if(lines < 1 ||
     pixels < 1 ||
     lines > FT_NOISE_MAX_CALIBRATION_LINES ||
     pixels > FT_CCD_PIXELS_READ) {
    return ft_fail(error, "dmax: %u calibration lines of %u pixels",
                   (unsigned)lines, (unsigned)pixels);
  }
  if(ft_is_positive_and_finite(scale_ppi) == false) {
    return ft_fail(error, "dmax: scale %g", scale_ppi);
  }
  uint8_t uses[FT_NOISE_MAX_CALIBRATION_LINES];
  uint32_t dark_count = 0;
  uint32_t white_count = 0;
  classify_lines_with_dark_after_white_as_neither(
    calibration, lines, pixels, uses, &dark_count, &white_count);
  if(dark_count < FT_NOISE_MIN_DARK_LINES ||
     white_count < FT_NOISE_MIN_WHITE_LINES) {
    return ft_fail(error, "dmax: %u dark / %u white lines (need %d / %d)",
                   (unsigned)dark_count, (unsigned)white_count,
                   FT_NOISE_MIN_DARK_LINES, FT_NOISE_MIN_WHITE_LINES);
  }
  uint32_t clipped =
    count_clipped_white_values(calibration, lines, pixels, uses);
  if(clipped > 0) {
    return ft_fail(error, "dmax: %u white values clipped at %d",
                   (unsigned)clipped, FT_ADC_RAW_MAX);
  }

  ft_dmax_measure result;
  memset(&result, 0, sizeof result);
  result.optical_scale_ppi = scale_ppi;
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
    fmin(result.read_noise_sigma_dn[0],
         fmin(result.read_noise_sigma_dn[1], result.read_noise_sigma_dn[2]));
  double highest_sigma =
    fmax(result.read_noise_sigma_dn[0],
         fmax(result.read_noise_sigma_dn[1], result.read_noise_sigma_dn[2]));
  if(highest_sigma > FT_DMAX_SIGMA_RATIO_MAX * lowest_sigma) {
    return ft_fail(error,
                   "dmax: dark lines not clean (sigma %.2f / %.2f / %.2f)",
                   result.read_noise_sigma_dn[0], result.read_noise_sigma_dn[1],
                   result.read_noise_sigma_dn[2]);
  }
  *measure_out = result;
  return 0;
}

static void remove_rows_at_scale_keeping_order(ft_dmax_table* table,
                                               const ft_dmax_measure* measure) {
  uint32_t kept = 0;
  for(uint32_t index = 0; index < table->count; index++) {
    double scale_ppi = table->rows[index].optical_scale_ppi;
    if(fabs(scale_ppi - measure->optical_scale_ppi) <=
       SAME_SCALE_TOLERANCE_PPI) {
      continue;
    }
    table->rows[kept] = table->rows[index];
    kept++;
  }
  table->count = kept;
}

static void drop_oldest_row(ft_dmax_table* table) {
  memmove(&table->rows[0], &table->rows[1],
          (FT_DMAX_TABLE_ROWS_MAX - 1) * sizeof table->rows[0]);
  table->count--;
}

void ft_put_dmax_measure(ft_dmax_table* table, const ft_dmax_measure* measure) {
  remove_rows_at_scale_keeping_order(table, measure);
  if(table->count == FT_DMAX_TABLE_ROWS_MAX) drop_oldest_row(table);
  table->rows[table->count] = *measure;
  table->count++;
}
