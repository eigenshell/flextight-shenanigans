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

void ft_add_edgeband_sample(ft_edgeband* band, double spread_um) {
  if(!isfinite(spread_um)) return;
  band->count++;
  double delta = spread_um - band->mean_um;
  band->mean_um += delta / band->count;
  band->m2 += delta * (spread_um - band->mean_um);
}

bool ft_get_edgeband_limits(const ft_edgeband* band, double* low,
                            double* high) {
  if(band->strips < FT_EDGEBAND_STRIPS_MIN || band->count < 2) return false;
  double m2 = band->m2 > 0 ? band->m2 : 0;
  double sd = sqrt(m2 / (band->count - 1));
  *low = band->mean_um - FT_EDGEBAND_Z95 * sd;
  *high = band->mean_um + FT_EDGEBAND_Z95 * sd;
  return true;
}

ft_edgeband_verdict ft_judge_edgeband(const ft_edgeband* band,
                                      double spread_um) {
  double low, high;
  if(!isfinite(spread_um)) return FT_EDGEBAND_NONE;
  if(!ft_get_edgeband_limits(band, &low, &high)) return FT_EDGEBAND_LEARNING;
  return spread_um < low || spread_um > high ? FT_EDGEBAND_OUT : FT_EDGEBAND_IN;
}

/* where profile crosses level between samples i and i + 1 */
static double crossing(const double* profile, uint32_t i, double level) {
  double d = profile[i + 1] - profile[i];
  if(!(fabs(d) > 0)) return i;
  return i + (level - profile[i]) / d;
}

double ft_measure_edge_rise(const double* profile, uint32_t n, uint32_t reach) {
  double low = HUGE_VAL, high = -HUGE_VAL;
  uint32_t middle = 0;
  if(profile == NULL || n < 4 || reach < 1) return NAN;
  for(uint32_t i = 0; i < n; i++) {
    if(profile[i] < low) low = profile[i];
    if(profile[i] > high) high = profile[i];
  }
  if(!(high - low >= FT_EDGE_CONTRAST_MIN)) return NAN;
  /* the middle: the first sample at or over half way (not the first) */
  for(middle = 1; middle < n; middle++) {
    if(profile[middle] >= (low + high) / 2) break;
  }
  if(middle == n) return NAN;
  /* the levels near the edge: the darkest within reach before the
   * middle, the brightest within reach after */
  uint32_t first = middle > reach ? middle - reach : 0;
  uint32_t last = middle + reach < n ? middle + reach : n - 1;
  double dark = HUGE_VAL, light = -HUGE_VAL;
  for(uint32_t i = first; i <= middle; i++) {
    if(profile[i] < dark) dark = profile[i];
  }
  for(uint32_t i = middle; i <= last; i++) {
    if(profile[i] > light) light = profile[i];
  }
  double rise = light - dark;
  if(!(rise >= FT_EDGE_CONTRAST_MIN)) return NAN;
  double level10 = dark + 0.1 * rise, level90 = dark + 0.9 * rise;
  /* 10 %: walking out from the middle, the first sample at or under */
  double x10 = NAN, x90 = NAN;
  for(uint32_t i = middle; i > first; i--) {
    if(profile[i - 1] <= level10) {
      x10 = crossing(profile, i - 1, level10);
      break;
    }
  }
  /* 90 %: walking in, the first sample at or over */
  for(uint32_t i = middle; i <= last; i++) {
    if(profile[i] >= level90) {
      x90 = crossing(profile, i - 1, level90);
      break;
    }
  }
  if(!isfinite(x10) || !isfinite(x90) || !(x90 > x10)) return NAN;
  return x90 - x10;
}

uint32_t ft_measure_long_edges(const double* profile, uint32_t n,
                               uint32_t reach, double* spread_px) {
  uint32_t half = n / 2, edges = 0;
  double sum = 0;
  *spread_px = NAN;
  if(profile == NULL || half < 4) return 0;
  double first = ft_measure_edge_rise(profile, half, reach);
  if(isfinite(first)) {
    sum += first;
    edges++;
  }
  /* the second half read from the line's end inward: a copy, reversed */
  double* reversed = malloc((size_t)half * sizeof *reversed);
  if(reversed != NULL) {
    for(uint32_t i = 0; i < half; i++) reversed[i] = profile[n - 1 - i];
    double second = ft_measure_edge_rise(reversed, half, reach);
    free(reversed);
    if(isfinite(second)) {
      sum += second;
      edges++;
    }
  }
  if(edges > 0) *spread_px = sum / edges;
  return edges;
}

int32_t ft_begin_edge_scan(ft_edge_scan* scan, uint32_t px, double ppi,
                           double along_mm, const ft_edgeband* history,
                           ft_err* error) {
  memset(scan, 0, sizeof *scan);
  scan->block = -1;
  if(px < 8 ||
     !(ppi > 0) ||
     !isfinite(ppi) ||
     !(along_mm >= 0) ||
     !isfinite(along_mm)) {
    return ft_fail(error, "edge scan: px, ppi or the window's start");
  }
  scan->sum = calloc(px, sizeof *scan->sum);
  scan->mean = calloc(px, sizeof *scan->mean);
  if(scan->sum == NULL || scan->mean == NULL) {
    ft_free_edge_scan(scan);
    return ft_fail(error, "edge scan: out of memory");
  }
  scan->px = px;
  scan->um_per_px = UM_PER_INCH / ppi;
  scan->mm_per_line = UM_PER_INCH / 1000 / ppi;
  scan->along_mm = along_mm;
  if(history != NULL) scan->history = *history;
  return 0;
}

/* the open block measured into blocks, then emptied */
static void close_block(ft_edge_scan* scan) {
  if(scan->block < 0 || scan->block_lines == 0) return;
  if(scan->count < FT_EDGE_SCAN_BLOCKS_MAX) {
    ft_edge_block* b = &scan->blocks[scan->count++];
    double spread_px = NAN;
    b->block = scan->block;
    b->lines = scan->block_lines;
    b->edges = 0;
    /* a block the scan only touched is not measured */
    if(scan->block_lines * scan->mm_per_line >= FT_EDGE_BLOCK_MIN_MM) {
      uint32_t reach =
        (uint32_t)lround(FT_EDGE_REACH_MM * 1000 / scan->um_per_px);
      for(uint32_t i = 0; i < scan->px; i++) {
        scan->mean[i] = scan->sum[i] / scan->block_lines;
      }
      b->edges = ft_measure_long_edges(scan->mean, scan->px,
                                       reach > 0 ? reach : 1, &spread_px);
    }
    b->spread_um = spread_px * scan->um_per_px;
    b->verdict = ft_judge_edgeband(&scan->history, b->spread_um);
  }
  memset(scan->sum, 0, (size_t)scan->px * sizeof *scan->sum);
  scan->block_lines = 0;
}

void ft_add_edge_lines(ft_edge_scan* scan, const float* rgb, uint32_t lines) {
  if(scan->sum == NULL || rgb == NULL) return;
  for(uint32_t line = 0; line < lines; line++) {
    double along = scan->along_mm + (scan->lines + 0.5) * scan->mm_per_line;
    int32_t block = (int32_t)floor(along / FT_EDGE_BLOCK_MM);
    const float* row = rgb + (size_t)line * scan->px * 3;
    if(block != scan->block) {
      close_block(scan);
      scan->block = block;
    }
    /* green: the sharpest channel, and no RGB alignment needed */
    for(uint32_t i = 0; i < scan->px; i++) scan->sum[i] += row[i * 3 + 1];
    scan->block_lines++;
    scan->lines++;
  }
}

void ft_end_edge_scan(ft_edge_scan* scan) {
  if(scan->sum == NULL) return;
  close_block(scan);
  scan->block = -1;
}

void ft_free_edge_scan(ft_edge_scan* scan) {
  free(scan->sum);
  free(scan->mean);
  scan->sum = NULL;
  scan->mean = NULL;
}

uint32_t ft_join_edge_scan(const ft_edge_scan* scan, ft_edgeband* history,
                           bool is_new_strip) {
  uint32_t joined = 0;
  for(uint32_t i = 0; i < scan->count; i++) {
    const ft_edge_block* b = &scan->blocks[i];
    if(b->verdict != FT_EDGEBAND_IN && b->verdict != FT_EDGEBAND_LEARNING) {
      continue;
    }
    ft_add_edgeband_sample(history, b->spread_um);
    joined++;
  }
  if(joined > 0 && is_new_strip) history->strips++;
  return joined;
}
