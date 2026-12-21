/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_HOLDER_CODE_H
#define SC_HOLDER_CODE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_holder_code.h"
#include "ft_preview.h"
#include "sc_run.h"

typedef struct sc_holder_code_filter {
  const sc_scan_sinks* stock_preview_sinks;
  const char* previewed_holder_id_or_null;
  sc_scan_sinks sinks;
  double output_ppi_across;
  uint32_t lead_lines;
  uint32_t dark_green_sums[FT_PREVIEW_PIXEL_COUNT];
  uint32_t white_green_sums[FT_PREVIEW_PIXEL_COUNT];
  uint16_t dark_green_means[FT_PREVIEW_PIXEL_COUNT];
  uint16_t white_green_means[FT_PREVIEW_PIXEL_COUNT];
  uint16_t line_green[FT_PREVIEW_PIXEL_COUNT];
  uint32_t calibration_lines_seen;
  int64_t image_lines_seen;
  uint32_t readable_pixels_per_line;
  ft_holder_code_votes lead_line_votes;
} sc_holder_code_filter;

void sc_start_holder_code_filter(sc_holder_code_filter* filter,
                                 const sc_scan_sinks* downstream_outliving_scan,
                                 double ppi);

void sc_start_lead_only_holder_code_filter(sc_holder_code_filter* filter,
                                           double ppi);

void sc_finish_holder_code_filter(
  const sc_holder_code_filter* filter,
  sc_scan_result* result_set_back_to_stock_preview_with_code);

#endif
