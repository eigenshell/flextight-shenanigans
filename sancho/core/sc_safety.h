/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SAFETY_H
#define SC_SAFETY_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_line_period.h"
#include "sancho.h"

bool sc_are_positions_ok(int64_t ccd, int64_t lens,
                         const sc_message_target* message);

#define SC_LINE_PERIOD_STRETCH_ONE_X10000 FT_LINE_PERIOD_STRETCH_ONE_X10000
#define SC_LINE_PERIOD_STRETCH_FLOOR_PER_UNIT_X10000 \
  FT_LINE_PERIOD_STRETCH_FLOOR_PER_UNIT_X10000

uint32_t sc_get_line_period_stretch_x10000(uint8_t line_period_byte,
                                           ft_line_period_setting setting);

uint32_t sc_get_line_period_stretch_bound_x10000(
  uint8_t line_period_byte, ft_line_period_setting setting);

int32_t sc_find_line_period_byte_for_exposure(uint32_t exposure_x100,
                                              ft_line_period_setting setting,
                                              uint8_t* line_period_byte);

typedef struct sc_drum_travel {
  int64_t first_line;
  int64_t lines_the_drum_starts_before_line_0;
  uint32_t window_lines;
  ft_line_period_setting line_period_setting;
  uint32_t resolution_field_ppi_x10000;
  uint8_t line_period_byte;
  int64_t holder_end_lines;
  int64_t lines_the_slowed_fields_may_round_past_the_end;
} sc_drum_travel;

typedef struct sc_unslowed_window {
  uint32_t resolution_field_or_0_when_not_slowed;
  uint32_t first_line;
  uint32_t lines;
} sc_unslowed_window;

int64_t sc_get_lines_the_slowed_fields_may_round_past_the_end(
  const sc_unslowed_window* window, const ft_holder* holder);

int32_t sc_fit_window_in_holder(const sc_drum_travel* travel,
                                uint32_t* window_lines_capped_for_the_stretch,
                                const sc_message_target* message);

bool sc_is_bin_dividing_12(uint32_t bin);

int64_t sc_cap_lines(int64_t wanted_or_0_for_whole_window,
                     uint32_t window_lines_never_exceeded);

typedef struct sc_crop_window {
  double output_ppi, x_across_mm, y_along_mm, w_mm, h_mm;
  int32_t bin_or_0_fastest;
  int64_t ccd_steps_or_curve, lens_steps;
  int64_t focus_offset_steps;
  bool is_offset_on_ccd_only;
} sc_crop_window;

int32_t sc_get_crop_bin(const sc_crop_window* window, double scale_ceiling_ppi);

int32_t sc_check_crop(const sc_crop_window* window, const ft_lens* lens,
                      const ft_holder* holder, int64_t* ccd_it_would_use,
                      int64_t* lens_it_would_use,
                      const sc_message_target* message);

#endif
