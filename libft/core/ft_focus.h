/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUS_H
#define FT_FOCUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_scanner_mark.h"

#define FT_LENS_CORRECTION_MAX 16

typedef struct ft_lens {
  double film_steps;
  double image_distance_offset_steps;
  double focal_length_steps;
  double pixel_pitch_inches;
  uint32_t correction_count;
  double correction_scale_ppi[FT_LENS_CORRECTION_MAX];
  double correction_tandem_steps[FT_LENS_CORRECTION_MAX];
  double ccd_focal_length_steps_or_0_same_as_lens;
  int32_t ccd_centre_pixel;
  char scanner_id_or_empty[FT_SCANNER_ID_BYTES + 1];
} ft_lens;

extern const ft_lens ft_lens_default;

double ft_get_lens_correction(const ft_lens* lens, double scale_ppi);

#define FT_CURVE_TRUSTED_MIN_SCALE_PPI 1500.0
#define FT_SCALE_MAX_PPI 6300.0
#define FT_EXPLICIT_POSITIONS_MIN_SCALE_PPI 980.0

#define FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS 4000L
#define FT_CALIBRATION_CCD_STEPS_COSTING_5_PERCENT 1200L
#define FT_CALIBRATION_CCD_BRACKET_MAX_STEPS 12000L

#define FT_SCAN_CCD_MIN_STEPS 56674L
#define FT_SCAN_CCD_MAX_STEPS 476000L
#define FT_SCAN_LENS_MIN_STEPS 217000L
#define FT_SCAN_LENS_MAX_STEPS 1018000L

#define FT_PARK_GAP_STEPS 1000L
#define FT_SCAN_GAP_MIN_STEPS 150000L

#define FT_DEPTH_OF_FIELD95_K 980.0

double ft_estimate_depth_of_field95_steps(const ft_lens* lens, double scale_ppi,
                                          int32_t bin);

int32_t ft_get_bin_for_ppi(double ppi, double scale_ceiling_ppi);

bool ft_is_ppi_supported(double ppi, double scale_ceiling_ppi);

int32_t ft_find_optics_positions(const ft_lens* lens, double scale_ppi,
                                 int64_t* ccd_steps, int64_t* lens_steps);

int32_t ft_find_optics_positions_at_any_scale(const ft_lens* lens,
                                              double scale_ppi,
                                              int64_t* ccd_steps,
                                              int64_t* lens_steps);

int32_t ft_find_focused_optics_positions(const ft_lens* lens, double scale_ppi,
                                         int64_t tandem_offset_steps,
                                         int64_t* ccd_steps,
                                         int64_t* lens_steps);

bool ft_are_positions_safe(int64_t ccd_steps, int64_t lens_steps);

#endif
