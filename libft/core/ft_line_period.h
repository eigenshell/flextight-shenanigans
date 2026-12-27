/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_LINE_PERIOD_H
#define FT_LINE_PERIOD_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_geom.h"

#define FT_LINE_PERIOD_BYTE_STOCK 2
#define FT_LINE_PERIOD_STRETCH_ONE_X10000 10000
#define FT_LINE_PERIOD_STRETCH_FLOOR_PER_UNIT_X10000 51
#define FT_FIRMWARE_PPI_MAX 6300
#define FT_RESOLUTION_FIELD_PER_PPI 10000
#define FT_LINE_PERIOD_BIN_1_PIXELS_MIN 1889
#define FT_LINE_PERIOD_BIN_1_PIXELS_MAX FT_CCD_PIXELS_READ

typedef struct ft_line_period_setting {
  uint32_t bin;
  uint32_t pixels_per_line;
} ft_line_period_setting;

bool ft_is_line_period_measured(ft_line_period_setting setting);

uint32_t ft_get_line_period_stretch_x10000(uint8_t line_period_byte,
                                           ft_line_period_setting setting);

uint32_t ft_get_line_period_stretch_bound_x10000(
  uint8_t line_period_byte, ft_line_period_setting setting);

int32_t ft_find_line_period_byte_for_exposure(uint32_t exposure_x100,
                                              ft_line_period_setting setting,
                                              uint8_t* line_period_byte);

uint32_t ft_get_stretched_drum_field(uint32_t field, uint32_t stretch_x10000);

bool ft_is_drum_resolution_field_within_reach(
  uint32_t stretched_resolution_field);

uint32_t ft_find_exposure_reach_x100(uint32_t window_ppi,
                                     ft_line_period_setting setting);

#endif
