/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_EDGEBAND_H
#define FT_EDGEBAND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define FT_EDGE_BLOCK_ALONG_MM 5.0
#define FT_EDGEBAND_STRIPS_BEFORE_JUDGING 5
#define FT_EDGEBAND_SD_FOR_95_PERCENT_BAND 1.959964
#define FT_EDGE_BLOCK_MIN_COVERED_MM 2.5
#define FT_EDGE_MIN_FLAT_FIELDED_RISE 0.05
#define FT_EDGE_LEVEL_SEARCH_EACH_SIDE_MM 0.5
#define FT_EDGE_SCAN_BLOCKS_MAX 64

typedef struct ft_edgeband_history {
  uint32_t strip_count;
  uint32_t block_count;
  double mean_um;
  double sum_of_squared_deviations_um2;
} ft_edgeband_history;

typedef enum ft_edgeband_verdict {
  FT_EDGEBAND_NONE,
  FT_EDGEBAND_LEARNING,
  FT_EDGEBAND_IN,
  FT_EDGEBAND_OUT
} ft_edgeband_verdict;

void ft_add_edgeband_sample(ft_edgeband_history* band, double spread_um);

bool ft_get_edgeband_limits(const ft_edgeband_history* band, double* low_um,
                            double* high_um);

ft_edgeband_verdict ft_judge_edgeband(const ft_edgeband_history* band,
                                      double spread_um);

double ft_measure_edge_rise(const double* dark_to_light_profile,
                            uint32_t sample_count, uint32_t reach_samples);

uint32_t ft_measure_long_edges(const double* across_profile,
                               uint32_t sample_count, uint32_t reach_samples,
                               double* mean_spread_px_or_nan);

typedef struct ft_edge_block {
  int32_t block;
  uint32_t lines_received;
  uint32_t edges;
  double spread_um;
  ft_edgeband_verdict verdict;
} ft_edge_block;

typedef struct ft_edge_scan {
  uint32_t line_pixels;
  double um_per_px;
  double mm_per_line;
  double first_line_along_mm;
  uint64_t lines_received;
  int32_t open_block;
  uint32_t open_block_lines;
  double* open_block_green_sums;
  double* block_mean_profile;
  ft_edge_block blocks[FT_EDGE_SCAN_BLOCKS_MAX];
  uint32_t count;
  ft_edgeband_history history_copy_at_start;
} ft_edge_scan;

int32_t ft_begin_edge_scan(ft_edge_scan* scan, uint32_t line_pixels,
                           double ppi_both_ways, double first_line_along_mm,
                           const ft_edgeband_history* history_or_null,
                           ft_err* error);

void ft_add_edge_lines(ft_edge_scan* scan, const float* flat_fielded_rgb_rows,
                       uint32_t row_count);

void ft_end_edge_scan(ft_edge_scan* scan);

void ft_free_edge_scan(ft_edge_scan* scan);

uint32_t ft_join_edge_scan(const ft_edge_scan* scan,
                           ft_edgeband_history* history,
                           bool is_first_scan_of_strip);

#endif
