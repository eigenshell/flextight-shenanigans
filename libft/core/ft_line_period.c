/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_line_period.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_plan.h"

#define LINE_PERIOD_BYTE_MAX 255
#define MARGIN_PERCENT_ON_THE_MEASURED_GROWTH 115
#define PERCENT 100

typedef struct line_time {
  int64_t at_byte_0_tenths_ns;
  int64_t per_unit_tenths_ns;
  int64_t per_unit_per_pixel_tenths_ns;
} line_time;

typedef struct measured_setting {
  uint32_t bin;
  uint32_t pixels_min;
  uint32_t pixels_max;
  line_time time;
  bool is_the_drum_bound_the_measured_stretch;
} measured_setting;

static const measured_setting PREVIEW_BIN_12_ANY_WIDTH = {
  12, 1, UINT32_MAX, {77850000, 0, 584}, false};

static const measured_setting MEASURED[] = {
  PREVIEW_BIN_12_ANY_WIDTH,
  {1,
   FT_LINE_PERIOD_BIN_1_PIXELS_MIN,
   FT_LINE_PERIOD_BIN_1_PIXELS_MAX,
   {960600000, 4700000, 0},
   true},
};

static const measured_setting* find_measured_or_null(
  ft_line_period_setting setting) {
  for(size_t index = 0; index < sizeof MEASURED / sizeof MEASURED[0]; index++) {
    const measured_setting* measured = &MEASURED[index];
    if(measured->bin == setting.bin &&
       setting.pixels_per_line >= measured->pixels_min &&
       setting.pixels_per_line <= measured->pixels_max)
      return measured;
  }
  return NULL;
}

static line_time get_line_time_or_the_preview_one_for_safety(
  ft_line_period_setting setting) {
  const measured_setting* measured = find_measured_or_null(setting);
  return measured != NULL ? measured->time : PREVIEW_BIN_12_ANY_WIDTH.time;
}

static int64_t get_unit_tenths_ns(const line_time* time,
                                  uint32_t pixels_per_line,
                                  int64_t growth_percent) {
  int64_t unit = time->per_unit_tenths_ns +
                 time->per_unit_per_pixel_tenths_ns * pixels_per_line;
  return unit * growth_percent / PERCENT;
}

static int64_t get_line_tenths_ns(const line_time* time, int64_t byte,
                                  int64_t unit_tenths_ns) {
  return time->at_byte_0_tenths_ns + byte * unit_tenths_ns;
}

static uint32_t get_stretch_x10000(uint8_t line_period_byte,
                                   ft_line_period_setting setting,
                                   int64_t growth_percent, bool is_rounded_up) {
  if(line_period_byte <= FT_LINE_PERIOD_BYTE_STOCK)
    return FT_LINE_PERIOD_STRETCH_ONE_X10000;
  line_time time = get_line_time_or_the_preview_one_for_safety(setting);
  int64_t unit =
    get_unit_tenths_ns(&time, setting.pixels_per_line, growth_percent);
  int64_t stock = get_line_tenths_ns(&time, FT_LINE_PERIOD_BYTE_STOCK, unit);
  int64_t longer = get_line_tenths_ns(&time, line_period_byte, unit);
  int64_t rounding = is_rounded_up ? stock - 1 : stock / 2;
  return (uint32_t)((longer * FT_LINE_PERIOD_STRETCH_ONE_X10000 + rounding) /
                    stock);
}

bool ft_is_line_period_measured(ft_line_period_setting setting) {
  return find_measured_or_null(setting) != NULL;
}

uint32_t ft_get_line_period_stretch_x10000(uint8_t line_period_byte,
                                           ft_line_period_setting setting) {
  return get_stretch_x10000(line_period_byte, setting, PERCENT, false);
}

uint32_t ft_get_line_period_stretch_bound_x10000(
  uint8_t line_period_byte, ft_line_period_setting setting) {
  if(line_period_byte <= FT_LINE_PERIOD_BYTE_STOCK)
    return FT_LINE_PERIOD_STRETCH_ONE_X10000;
  const measured_setting* measured = find_measured_or_null(setting);
  if(measured != NULL && measured->is_the_drum_bound_the_measured_stretch)
    return ft_get_line_period_stretch_x10000(line_period_byte, setting);
  uint32_t units_above_stock =
    (uint32_t)line_period_byte - FT_LINE_PERIOD_BYTE_STOCK;
  uint32_t floor_whatever_the_setting =
    FT_LINE_PERIOD_STRETCH_ONE_X10000 +
    units_above_stock * FT_LINE_PERIOD_STRETCH_FLOOR_PER_UNIT_X10000;
  uint32_t grown_with_margin = get_stretch_x10000(
    line_period_byte, setting, MARGIN_PERCENT_ON_THE_MEASURED_GROWTH, true);
  return grown_with_margin > floor_whatever_the_setting
           ? grown_with_margin
           : floor_whatever_the_setting;
}

int32_t ft_find_line_period_byte_for_exposure(uint32_t exposure_x100,
                                              ft_line_period_setting setting,
                                              uint8_t* line_period_byte) {
  *line_period_byte = FT_LINE_PERIOD_BYTE_STOCK;
  if(exposure_x100 <= FT_EXPOSURE_STOCK_X100) return 0;
  if(exposure_x100 > FT_EXPOSURE_MAX_MEASURED_LINEAR_X100) return -1;
  const measured_setting* measured = find_measured_or_null(setting);
  if(measured == NULL) return -1;
  int64_t unit =
    get_unit_tenths_ns(&measured->time, setting.pixels_per_line, PERCENT);
  if(unit <= 0) return -1;
  int64_t stock =
    get_line_tenths_ns(&measured->time, FT_LINE_PERIOD_BYTE_STOCK, unit);
  int64_t wanted_extra_tenths_ns =
    stock * (int64_t)exposure_x100 / FT_EXPOSURE_STOCK_X100 -
    measured->time.at_byte_0_tenths_ns;
  int64_t byte = (wanted_extra_tenths_ns + unit / 2) / unit;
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
                                     ft_line_period_setting setting) {
  if(window_ppi > FT_FIRMWARE_PPI_MAX) return FT_EXPOSURE_STOCK_X100;
  uint32_t resolution_field = window_ppi * FT_RESOLUTION_FIELD_PER_PPI;
  for(uint32_t exposure = FT_EXPOSURE_MAX_MEASURED_LINEAR_X100;
      exposure > FT_EXPOSURE_STOCK_X100; exposure--) {
    uint8_t line_period_byte;
    if(ft_find_line_period_byte_for_exposure(exposure, setting,
                                             &line_period_byte) != 0)
      continue;
    uint32_t stretch =
      ft_get_line_period_stretch_x10000(line_period_byte, setting);
    if(ft_is_drum_resolution_field_within_reach(
         ft_get_stretched_drum_field(resolution_field, stretch)))
      return exposure;
  }
  return FT_EXPOSURE_STOCK_X100;
}
