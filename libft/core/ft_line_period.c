/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_line_period.h"

#include <stdbool.h>
#include <stdint.h>

#include "ft_plan.h"

#define BIN_12_LINE_TIME_AT_BYTE_0_TENTHS_NS 77850000
#define LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_AT_BIN_12 584
#define LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_WITH_15_PERCENT_MARGIN 672
#define LINE_PERIOD_BYTE_MAX 255

static int64_t get_line_time_tenths_ns(int64_t line_period_byte,
                                       int64_t unit_tenths_ns) {
  return BIN_12_LINE_TIME_AT_BYTE_0_TENTHS_NS +
         line_period_byte * unit_tenths_ns;
}

static uint32_t get_stretch_x10000(uint8_t line_period_byte,
                                   uint32_t pixels_per_line,
                                   int64_t unit_tenths_ns_per_pixel,
                                   bool is_rounded_up) {
  if(line_period_byte <= FT_LINE_PERIOD_BYTE_STOCK)
    return FT_LINE_PERIOD_STRETCH_ONE_X10000;
  int64_t unit_tenths_ns = unit_tenths_ns_per_pixel * pixels_per_line;
  int64_t stock =
    get_line_time_tenths_ns(FT_LINE_PERIOD_BYTE_STOCK, unit_tenths_ns);
  int64_t longer = get_line_time_tenths_ns(line_period_byte, unit_tenths_ns);
  int64_t rounding = is_rounded_up ? stock - 1 : stock / 2;
  return (uint32_t)((longer * FT_LINE_PERIOD_STRETCH_ONE_X10000 + rounding) /
                    stock);
}

uint32_t ft_get_line_period_stretch_x10000(uint8_t line_period_byte,
                                           uint32_t pixels_per_line) {
  return get_stretch_x10000(line_period_byte, pixels_per_line,
                            LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_AT_BIN_12,
                            false);
}

uint32_t ft_get_line_period_stretch_bound_x10000(uint8_t line_period_byte,
                                                 uint32_t pixels_per_line) {
  if(line_period_byte <= FT_LINE_PERIOD_BYTE_STOCK)
    return FT_LINE_PERIOD_STRETCH_ONE_X10000;
  uint32_t units_above_stock =
    (uint32_t)line_period_byte - FT_LINE_PERIOD_BYTE_STOCK;
  uint32_t floor_whatever_the_width =
    FT_LINE_PERIOD_STRETCH_ONE_X10000 +
    units_above_stock * FT_LINE_PERIOD_STRETCH_FLOOR_PER_UNIT_X10000;
  uint32_t grown_with_the_width = get_stretch_x10000(
    line_period_byte, pixels_per_line,
    LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_WITH_15_PERCENT_MARGIN, true);
  return grown_with_the_width > floor_whatever_the_width
           ? grown_with_the_width
           : floor_whatever_the_width;
}

int32_t ft_find_line_period_byte_for_exposure(uint32_t exposure_x100,
                                              uint32_t pixels_per_line,
                                              uint8_t* line_period_byte) {
  *line_period_byte = FT_LINE_PERIOD_BYTE_STOCK;
  if(exposure_x100 <= FT_EXPOSURE_STOCK_X100) return 0;
  if(exposure_x100 > FT_EXPOSURE_MAX_MEASURED_LINEAR_X100) return -1;
  int64_t unit_tenths_ns =
    (int64_t)LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_AT_BIN_12 * pixels_per_line;
  if(unit_tenths_ns <= 0) return -1;
  int64_t stock =
    get_line_time_tenths_ns(FT_LINE_PERIOD_BYTE_STOCK, unit_tenths_ns);
  int64_t wanted_extra_tenths_ns =
    stock * (int64_t)exposure_x100 / FT_EXPOSURE_STOCK_X100 -
    BIN_12_LINE_TIME_AT_BYTE_0_TENTHS_NS;
  int64_t byte = (wanted_extra_tenths_ns + unit_tenths_ns / 2) / unit_tenths_ns;
  if(byte > LINE_PERIOD_BYTE_MAX) return -1;
  if(byte <= FT_LINE_PERIOD_BYTE_STOCK) return 0;
  *line_period_byte = (uint8_t)byte;
  return 0;
}

uint32_t ft_get_stretched_drum_field(uint32_t field, uint32_t stretch_x10000) {
  uint64_t one = FT_LINE_PERIOD_STRETCH_ONE_X10000;
  return (uint32_t)(((uint64_t)field * stretch_x10000 + one / 2) / one);
}

bool ft_is_drum_resolution_field_within_reach(
  uint32_t stretched_resolution_field) {
  return stretched_resolution_field <=
         (uint32_t)FT_FIRMWARE_PPI_MAX * FT_RESOLUTION_FIELD_PER_PPI;
}

uint32_t ft_find_exposure_reach_x100(uint32_t window_ppi,
                                     uint32_t pixels_per_line) {
  if(window_ppi > FT_FIRMWARE_PPI_MAX) return FT_EXPOSURE_STOCK_X100;
  uint32_t resolution_field = window_ppi * FT_RESOLUTION_FIELD_PER_PPI;
  for(uint32_t exposure = FT_EXPOSURE_MAX_MEASURED_LINEAR_X100;
      exposure > FT_EXPOSURE_STOCK_X100; exposure--) {
    uint8_t line_period_byte;
    if(ft_find_line_period_byte_for_exposure(exposure, pixels_per_line,
                                             &line_period_byte) != 0)
      continue;
    uint32_t stretch =
      ft_get_line_period_stretch_x10000(line_period_byte, pixels_per_line);
    if(ft_is_drum_resolution_field_within_reach(
         ft_get_stretched_drum_field(resolution_field, stretch)))
      return exposure;
  }
  return FT_EXPOSURE_STOCK_X100;
}
