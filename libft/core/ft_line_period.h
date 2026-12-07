/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_LINE_PERIOD_H
#define FT_LINE_PERIOD_H

#include <stdbool.h>
#include <stdint.h>

#define FT_LINE_PERIOD_BYTE_STOCK 2
#define FT_LINE_PERIOD_STRETCH_ONE_X10000 10000
#define FT_LINE_PERIOD_STRETCH_FLOOR_PER_UNIT_X10000 51
#define FT_FIRMWARE_PPI_MAX 6300
#define FT_RESOLUTION_FIELD_PER_PPI 10000

uint32_t ft_get_line_period_stretch_x10000(uint8_t line_period_byte,
                                           uint32_t pixels_per_line);

uint32_t ft_get_line_period_stretch_bound_x10000(uint8_t line_period_byte,
                                                 uint32_t pixels_per_line);

int32_t ft_find_line_period_byte_for_exposure(uint32_t exposure_x100,
                                              uint32_t pixels_per_line,
                                              uint8_t* line_period_byte);

uint32_t ft_get_stretched_drum_field(uint32_t field, uint32_t stretch_x10000);

bool ft_is_drum_resolution_field_within_reach(
  uint32_t stretched_resolution_field);

uint32_t ft_find_exposure_reach_x100(uint32_t window_ppi,
                                     uint32_t pixels_per_line);

#endif
