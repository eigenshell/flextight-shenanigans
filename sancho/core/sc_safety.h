/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SAFETY_H
#define SC_SAFETY_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "sancho.h"

#define SC_CROP_X_MAX_MM FT_CROP_ACROSS_MAX_MM
#define SC_CROP_Y_MAX_MM FT_CROP_ALONG_MAX_MM

bool sc_are_positions_ok(int64_t ccd, int64_t lens,
                         const sc_message_target* message);

int32_t sc_check_holder_end(int64_t start_line, uint32_t lines,
                            uint32_t resolution_field_ppi_x10000,
                            const sc_message_target* message);

int64_t sc_cap_lines(int64_t wanted_or_0_for_whole_window,
                     uint32_t window_lines_never_exceeded);

typedef struct sc_crop_window {
  double output_ppi, x_across_mm, y_along_mm, w_mm, h_mm;
  int32_t bin_or_0_fastest;
  int64_t ccd_steps_or_curve, lens_steps;
  int64_t focus_offset_steps;
  bool is_offset_on_ccd_only;
} sc_crop_window;

int32_t sc_get_crop_bin(const sc_crop_window* window);

int32_t sc_check_crop(const sc_crop_window* window, const ft_lens* lens,
                      int64_t* ccd_it_would_use, int64_t* lens_it_would_use,
                      const sc_message_target* message);

#endif
