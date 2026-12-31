/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DMAX_CAL_H
#define FT_DMAX_CAL_H

#include <stdint.h>

#include "ft.h"

#define FT_ADC_RAW_MAX 16383
#define FT_DMAX_SIGMA_RATIO_MAX 2.0
#define FT_DMAX_TABLE_ROWS_MAX 8
#define FT_DMAX_TAKEN_TEXT_BYTES 32
#define FT_DMAX_STRIP_TEXT_BYTES 64

typedef struct ft_dmax_measure {
  double optical_scale_ppi;
  uint32_t dark_lines;
  uint32_t white_lines;
  double mean_dark_dn[3];
  double mean_white_minus_dark_dn[3];
  double read_noise_sigma_dn[3];
  double dmax[3];
  char taken_text_or_empty[FT_DMAX_TAKEN_TEXT_BYTES];
} ft_dmax_measure;

typedef struct ft_clipping_white {
  char learned_on_strip[FT_DMAX_STRIP_TEXT_BYTES];
  double dn_or_0;
  double dn_or_0_for_that_strip;
} ft_clipping_white;

typedef struct ft_dmax_table {
  uint32_t count;
  ft_dmax_measure rows[FT_DMAX_TABLE_ROWS_MAX];
  ft_clipping_white clipping_white;
} ft_dmax_table;

int32_t ft_measure_dmax(const uint16_t* calibration_raw, uint32_t lines,
                        uint32_t pixels, double optical_scale_ppi,
                        ft_dmax_measure* measure_out, ft_err* error);

void ft_put_dmax_measure(ft_dmax_table* table, const ft_dmax_measure* measure);

#endif
