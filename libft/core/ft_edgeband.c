/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_edgeband.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"

#define UM_PER_INCH 25400.0
#define NO_OPEN_BLOCK -1
#define SHARPEST_CHANNEL_GREEN 1

void ft_add_edgeband_sample(ft_edgeband_history* band, double spread_um) {
  if(!isfinite(spread_um)) return;
  band->block_count++;
  double delta = spread_um - band->mean_um;
  band->mean_um += delta / band->block_count;
  band->sum_of_squared_deviations_um2 += delta * (spread_um - band->mean_um);
}

bool ft_get_edgeband_limits(const ft_edgeband_history* band, double* low_um,
                            double* high_um) {
  if(band->strip_count < FT_EDGEBAND_STRIPS_BEFORE_JUDGING ||
     band->block_count < 2) {
    return false;
  }
  double m2 = band->sum_of_squared_deviations_um2 > 0
                ? band->sum_of_squared_deviations_um2
                : 0;
  double sd = sqrt(m2 / (band->block_count - 1));
  *low_um = band->mean_um - FT_EDGEBAND_SD_FOR_95_PERCENT_BAND * sd;
  *high_um = band->mean_um + FT_EDGEBAND_SD_FOR_95_PERCENT_BAND * sd;
  return true;
}

ft_edgeband_verdict ft_judge_edgeband(const ft_edgeband_history* band,
                                      double spread_um) {
  double low, high;
  if(!isfinite(spread_um)) return FT_EDGEBAND_NONE;
  if(!ft_get_edgeband_limits(band, &low, &high)) return FT_EDGEBAND_LEARNING;
  return spread_um < low || spread_um > high ? FT_EDGEBAND_OUT : FT_EDGEBAND_IN;
}

static double interpolate_crossing_after_sample(const double* profile,
                                                uint32_t index, double level) {
  double d = profile[index + 1] - profile[index];
  if(!(fabs(d) > 0)) return index;
  return index + (level - profile[index]) / d;
}

static uint32_t first_sample_after_start_at_or_over_half_way(
  const double* profile, uint32_t sample_count, double low, double high) {
  uint32_t middle;
  for(middle = 1; middle < sample_count; middle++) {
    if(profile[middle] >= (low + high) / 2) break;
  }
  return middle;
}

static double darkest_between(const double* profile, uint32_t first,
                              uint32_t last) {
  double dark = HUGE_VAL;
  for(uint32_t i = first; i <= last; i++) {
    if(profile[i] < dark) dark = profile[i];
  }
  return dark;
}

static double brightest_between(const double* profile, uint32_t first,
                                uint32_t last) {
  double light = -HUGE_VAL;
  for(uint32_t i = first; i <= last; i++) {
    if(profile[i] > light) light = profile[i];
  }
  return light;
}

static double walk_out_to_first_at_or_under(const double* profile,
                                            uint32_t middle, uint32_t first,
                                            double level) {
  for(uint32_t i = middle; i > first; i--) {
    if(profile[i - 1] <= level) {
      return interpolate_crossing_after_sample(profile, i - 1, level);
    }
  }
  return NAN;
}

static double walk_in_to_first_at_or_over(const double* profile,
                                          uint32_t middle, uint32_t last,
                                          double level) {
  for(uint32_t i = middle; i <= last; i++) {
    if(profile[i] >= level) {
      return interpolate_crossing_after_sample(profile, i - 1, level);
    }
  }
  return NAN;
}

double ft_measure_edge_rise(const double* dark_to_light_profile,
                            uint32_t sample_count, uint32_t reach_samples) {
  const double* profile = dark_to_light_profile;
  double low = HUGE_VAL, high = -HUGE_VAL;
  if(profile == NULL || sample_count < 4 || reach_samples < 1) return NAN;
  for(uint32_t i = 0; i < sample_count; i++) {
    if(profile[i] < low) low = profile[i];
    if(profile[i] > high) high = profile[i];
  }
  if(!(high - low >= FT_EDGE_MIN_FLAT_FIELDED_RISE)) return NAN;
  uint32_t middle = first_sample_after_start_at_or_over_half_way(
    profile, sample_count, low, high);
  if(middle == sample_count) return NAN;
  uint32_t first = middle > reach_samples ? middle - reach_samples : 0;
  uint32_t last = middle + reach_samples < sample_count ? middle + reach_samples
                                                        : sample_count - 1;
  double dark = darkest_between(profile, first, middle);
  double light = brightest_between(profile, middle, last);
  double rise = light - dark;
  if(!(rise >= FT_EDGE_MIN_FLAT_FIELDED_RISE)) return NAN;
  double level10 = dark + 0.1 * rise, level90 = dark + 0.9 * rise;
  double x10 = walk_out_to_first_at_or_under(profile, middle, first, level10);
  double x90 = walk_in_to_first_at_or_over(profile, middle, last, level90);
  if(!isfinite(x10) || !isfinite(x90) || !(x90 > x10)) return NAN;
  return x90 - x10;
}

static double measure_rise_from_line_end(const double* across_profile,
                                         uint32_t sample_count, uint32_t half,
                                         uint32_t reach_samples) {
  double* reversed = malloc((size_t)half * sizeof *reversed);
  if(reversed == NULL) return NAN;
  for(uint32_t i = 0; i < half; i++) {
    reversed[i] = across_profile[sample_count - 1 - i];
  }
  double rise = ft_measure_edge_rise(reversed, half, reach_samples);
  free(reversed);
  return rise;
}

uint32_t ft_measure_long_edges(const double* across_profile,
                               uint32_t sample_count, uint32_t reach_samples,
                               double* mean_spread_px_or_nan) {
  uint32_t half = sample_count / 2, edges = 0;
  double sum = 0;
  *mean_spread_px_or_nan = NAN;
  if(across_profile == NULL || half < 4) return 0;
  double first = ft_measure_edge_rise(across_profile, half, reach_samples);
  if(isfinite(first)) {
    sum += first;
    edges++;
  }
  double second = measure_rise_from_line_end(across_profile, sample_count, half,
                                             reach_samples);
  if(isfinite(second)) {
    sum += second;
    edges++;
  }
  if(edges > 0) *mean_spread_px_or_nan = sum / edges;
  return edges;
}

int32_t ft_begin_edge_scan(ft_edge_scan* scan, uint32_t line_pixels,
                           double ppi_both_ways, double first_line_along_mm,
                           const ft_edgeband_history* history_or_null,
                           ft_err* error) {
  memset(scan, 0, sizeof *scan);
  scan->open_block = NO_OPEN_BLOCK;
  if(line_pixels < 8 ||
     !(ppi_both_ways > 0) ||
     !isfinite(ppi_both_ways) ||
     !(first_line_along_mm >= 0) ||
     !isfinite(first_line_along_mm)) {
    return ft_fail(error, "edge scan: px, ppi or the window's start");
  }
  scan->open_block_green_sums =
    calloc(line_pixels, sizeof *scan->open_block_green_sums);
  scan->block_mean_profile =
    calloc(line_pixels, sizeof *scan->block_mean_profile);
  if(scan->open_block_green_sums == NULL || scan->block_mean_profile == NULL) {
    ft_free_edge_scan(scan);
    return ft_fail(error, "edge scan: out of memory");
  }
  scan->line_pixels = line_pixels;
  scan->um_per_px = UM_PER_INCH / ppi_both_ways;
  scan->mm_per_line = UM_PER_INCH / 1000 / ppi_both_ways;
  scan->first_line_along_mm = first_line_along_mm;
  if(history_or_null != NULL) scan->history_copy_at_start = *history_or_null;
  return 0;
}

static void measure_and_empty_open_block(ft_edge_scan* scan) {
  if(scan->open_block < 0 || scan->open_block_lines == 0) return;
  if(scan->count < FT_EDGE_SCAN_BLOCKS_MAX) {
    ft_edge_block* b = &scan->blocks[scan->count++];
    double spread_px = NAN;
    b->block = scan->open_block;
    b->lines_received = scan->open_block_lines;
    b->edges = 0;
    bool is_covered_enough = scan->open_block_lines * scan->mm_per_line >=
                             FT_EDGE_BLOCK_MIN_COVERED_MM;
    if(is_covered_enough) {
      uint32_t reach = (uint32_t)lround(
        FT_EDGE_LEVEL_SEARCH_EACH_SIDE_MM * 1000 / scan->um_per_px);
      for(uint32_t i = 0; i < scan->line_pixels; i++) {
        scan->block_mean_profile[i] =
          scan->open_block_green_sums[i] / scan->open_block_lines;
      }
      b->edges =
        ft_measure_long_edges(scan->block_mean_profile, scan->line_pixels,
                              reach > 0 ? reach : 1, &spread_px);
    }
    b->spread_um = spread_px * scan->um_per_px;
    b->verdict = ft_judge_edgeband(&scan->history_copy_at_start, b->spread_um);
  }
  memset(scan->open_block_green_sums, 0,
         (size_t)scan->line_pixels * sizeof *scan->open_block_green_sums);
  scan->open_block_lines = 0;
}

void ft_add_edge_lines(ft_edge_scan* scan, const float* flat_fielded_rgb_rows,
                       uint32_t row_count) {
  if(scan->open_block_green_sums == NULL || flat_fielded_rgb_rows == NULL) {
    return;
  }
  for(uint32_t line = 0; line < row_count; line++) {
    double line_middle_along_mm =
      scan->first_line_along_mm +
      (scan->lines_received + 0.5) * scan->mm_per_line;
    int32_t block =
      (int32_t)floor(line_middle_along_mm / FT_EDGE_BLOCK_ALONG_MM);
    const float* row =
      flat_fielded_rgb_rows + (size_t)line * scan->line_pixels * 3;
    if(block != scan->open_block) {
      measure_and_empty_open_block(scan);
      scan->open_block = block;
    }
    for(uint32_t i = 0; i < scan->line_pixels; i++) {
      scan->open_block_green_sums[i] += row[i * 3 + SHARPEST_CHANNEL_GREEN];
    }
    scan->open_block_lines++;
    scan->lines_received++;
  }
}

void ft_end_edge_scan(ft_edge_scan* scan) {
  if(scan->open_block_green_sums == NULL) return;
  measure_and_empty_open_block(scan);
  scan->open_block = NO_OPEN_BLOCK;
}

void ft_free_edge_scan(ft_edge_scan* scan) {
  free(scan->open_block_green_sums);
  free(scan->block_mean_profile);
  scan->open_block_green_sums = NULL;
  scan->block_mean_profile = NULL;
}

uint32_t ft_join_edge_scan(const ft_edge_scan* scan,
                           ft_edgeband_history* history,
                           bool is_first_scan_of_strip) {
  uint32_t joined = 0;
  for(uint32_t i = 0; i < scan->count; i++) {
    const ft_edge_block* b = &scan->blocks[i];
    if(b->verdict != FT_EDGEBAND_IN && b->verdict != FT_EDGEBAND_LEARNING) {
      continue;
    }
    ft_add_edgeband_sample(history, b->spread_um);
    joined++;
  }
  if(joined > 0 && is_first_scan_of_strip) history->strip_count++;
  return joined;
}
