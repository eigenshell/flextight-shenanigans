/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_safety.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_preview.h"
#include "sc_commands.h"
#include "sc_internal.h"
#include "sc_run.h"

#define READEXT_MAX_BYTES 60000
#define BYTES_PER_PIXEL 6
#define MIN_CROP_PPI 525
#define MAX_CROP_PPI 6300
#define MM_PER_INCH 25.4
#define HOLDER_END_AND_FIRST_LINE_ROUND_BY_LESS_THAN_LINES 2

bool sc_are_positions_ok(int64_t ccd, int64_t lens,
                         const sc_message_target* message) {
  if(ft_are_positions_safe(ccd, lens)) return true;
  sc_say(message, SC_MESSAGE_ERROR,
         "CCD/lens %" PRId64 "/%" PRId64
         " outside the safe range (CCD "
         "%ld..%ld, lens %ld..%ld, lens - CCD >= %ld)\n",
         ccd, lens, FT_SCAN_CCD_MIN_STEPS, FT_SCAN_CCD_MAX_STEPS,
         FT_SCAN_LENS_MIN_STEPS, FT_SCAN_LENS_MAX_STEPS, FT_SCAN_GAP_MIN_STEPS);
  return false;
}

uint32_t sc_get_line_period_stretch_x10000(uint8_t line_period_byte,
                                           ft_line_period_setting setting) {
  return ft_get_line_period_stretch_x10000(line_period_byte, setting);
}

uint32_t sc_get_line_period_stretch_bound_x10000(
  uint8_t line_period_byte, ft_line_period_setting setting) {
  return ft_get_line_period_stretch_bound_x10000(line_period_byte, setting);
}

int32_t sc_find_line_period_byte_for_exposure(uint32_t exposure_x100,
                                              ft_line_period_setting setting,
                                              uint8_t* line_period_byte) {
  return ft_find_line_period_byte_for_exposure(exposure_x100, setting,
                                               line_period_byte);
}

int64_t sc_get_lines_the_slowed_fields_may_round_past_the_end(
  const sc_unslowed_window* window, const ft_holder* holder) {
  uint32_t resolution_field = window->resolution_field_or_0_when_not_slowed;
  if(resolution_field == 0) return 0;
  int64_t end_line = (int64_t)window->first_line + window->lines;
  bool did_it_end_inside_the_holder_unslowed =
    end_line <= ft_get_holder_end_lines(holder, resolution_field);
  return did_it_end_inside_the_holder_unslowed
           ? HOLDER_END_AND_FIRST_LINE_ROUND_BY_LESS_THAN_LINES
           : 0;
}

static bool does_the_window_end_in_the_holder_but_for_rounding(
  const sc_drum_travel* travel, int64_t lines_left, uint32_t stretch) {
  int64_t lines_left_unrounded =
    lines_left + travel->lines_the_slowed_fields_may_round_past_the_end;
  return (int64_t)travel->window_lines * stretch <=
         lines_left_unrounded * SC_LINE_PERIOD_STRETCH_ONE_X10000;
}

int32_t sc_fit_window_in_holder(const sc_drum_travel* travel,
                                uint32_t* lines_out,
                                const sc_message_target* message) {
  int64_t holder_lines = travel->holder_end_lines;
  int64_t first_drum_line =
    travel->first_line - travel->lines_the_drum_starts_before_line_0;
  int64_t lines_left = holder_lines - first_drum_line;
  if(travel->first_line < 0 || (int64_t)travel->window_lines > lines_left) {
    sc_say(message, SC_MESSAGE_ERROR,
           "start line %" PRId64 " + %" PRIu32
           " lines is past the holder end "
           "(%" PRId64 " lines at %" PRIu32 " ppi)\n",
           travel->first_line, travel->window_lines, holder_lines,
           travel->resolution_field_ppi_x10000 / 10000);
    return -1;
  }
  uint32_t stretch = sc_get_line_period_stretch_bound_x10000(
    travel->line_period_byte, travel->line_period_setting);
  int64_t lines_the_stretch_allows =
    lines_left * SC_LINE_PERIOD_STRETCH_ONE_X10000 / stretch;
  if(lines_the_stretch_allows <= 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "line-period byte %u: no line fits before the holder end\n",
           (unsigned)travel->line_period_byte);
    return -1;
  }
  *lines_out = travel->window_lines;
  if(does_the_window_end_in_the_holder_but_for_rounding(travel, lines_left,
                                                        stretch))
    return 0;
  if((int64_t)travel->window_lines > lines_the_stretch_allows) {
    *lines_out = (uint32_t)lines_the_stretch_allows;
    sc_say(message, SC_MESSAGE_OUT,
           "line-period byte %u stretches drum travel up to x%.4f: window "
           "capped to %" PRIu32 " lines\n",
           (unsigned)travel->line_period_byte,
           stretch / (double)SC_LINE_PERIOD_STRETCH_ONE_X10000, *lines_out);
  }
  return 0;
}

bool sc_is_bin_dividing_12(uint32_t bin) {
  return bin >= 1 &&
         bin <= SC_RUN_BIN_TIMES_BIN_DIVIDER &&
         SC_RUN_BIN_TIMES_BIN_DIVIDER % bin == 0;
}

int64_t sc_cap_lines(int64_t wanted, uint32_t window_lines) {
  if(wanted <= 0 || wanted > (int64_t)window_lines) return window_lines;
  return wanted;
}

int32_t sc_get_crop_bin(const sc_crop_window* window,
                        double scale_ceiling_ppi) {
  if(window->bin_or_0_fastest == 0)
    return ft_get_bin_for_ppi(window->output_ppi, scale_ceiling_ppi);
  if(window->bin_or_0_fastest > 0 &&
     ft_is_bin_usable(window->output_ppi, (uint32_t)window->bin_or_0_fastest,
                      scale_ceiling_ppi))
    return window->bin_or_0_fastest;
  double scale = window->output_ppi * window->bin_or_0_fastest;
  bool has_explicit_positions = window->ccd_steps_or_curve >= 0;
  if(has_explicit_positions &&
     window->bin_or_0_fastest >= 1 &&
     SC_RUN_BIN_TIMES_BIN_DIVIDER % window->bin_or_0_fastest == 0 &&
     scale >= FT_EXPLICIT_POSITIONS_MIN_SCALE_PPI - 1e-6 &&
     scale <= scale_ceiling_ppi + 1e-6)
    return window->bin_or_0_fastest;
  return -1;
}

static bool is_within_and_not_nan(double value, double min, double max) {
  return value >= min && value <= max;
}

static bool is_inside_crop_area_and_not_nan(const sc_crop_window* window,
                                            const ft_holder* holder) {
  return window->x_across_mm >= 0 &&
         window->w_mm > 0 &&
         window->x_across_mm + window->w_mm <= holder->width_mm &&
         window->y_along_mm >= 0 &&
         window->h_mm > 0 &&
         window->y_along_mm + window->h_mm <= holder->end_mm;
}

static bool is_on_ccd_and_not_nan(double first_ccd_pixel,
                                  double width_ccd_pixels) {
  return first_ccd_pixel >= FT_CCD_PIXEL_AT_WINDOW_X_0 &&
         first_ccd_pixel + width_ccd_pixels <=
           FT_CCD_PIXEL_AT_WINDOW_X_0 + FT_CCD_PIXELS_READ;
}

int32_t sc_check_crop(const sc_crop_window* window, const ft_lens* lens,
                      const ft_holder* holder, int64_t* ccd_out,
                      int64_t* lens_out, const sc_message_target* message) {
  const sc_crop_window* r = window;
  int64_t ccd = r->ccd_steps_or_curve, optic = r->lens_steps;

  if(!isfinite(r->output_ppi) ||
     !isfinite(r->x_across_mm) ||
     !isfinite(r->y_along_mm) ||
     !isfinite(r->w_mm) ||
     !isfinite(r->h_mm)) {
    sc_say(message, SC_MESSAGE_ERROR, "crop: non-finite window\n");
    return -1;
  }
  if(is_within_and_not_nan(r->output_ppi, MIN_CROP_PPI, MAX_CROP_PPI) ==
     false) {
    sc_say(message, SC_MESSAGE_ERROR, "crop: ppi 525..6300\n");
    return -1;
  }
  if(is_inside_crop_area_and_not_nan(r, holder) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: window outside the holder area FlexColor "
           "scanned (x+w <= %g mm, y+h <= %g mm)\n",
           holder->width_mm, holder->end_mm);
    return -1;
  }
  double scale_ceiling_ppi = ft_get_holder_scale_ceiling_ppi(holder);
  int32_t bin = sc_get_crop_bin(r, scale_ceiling_ppi);
  if(bin < 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: bin %" PRId32
           " not usable at %g ppi (the optics ppi x "
           "bin must be %.0f..%.0f)\n",
           r->bin_or_0_fastest, r->output_ppi, FT_CURVE_TRUSTED_MIN_SCALE_PPI,
           scale_ceiling_ppi);
    return -1;
  }
  double scale = r->output_ppi * bin;
  int64_t pixels = ft_get_output_pixels_from_mm(r->w_mm, r->output_ppi);
  int64_t lines = ft_get_output_pixels_from_mm(r->h_mm, r->output_ppi);
  if(pixels * BYTES_PER_PIXEL > READEXT_MAX_BYTES) {
    sc_say(message, SC_MESSAGE_ERROR, "crop: line too long for one ReadExt\n");
    return -1;
  }
  bool is_zero_width_in_descriptor = pixels <= 0;
  if(is_zero_width_in_descriptor) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: w %g mm rounds to 0 pixels at %g ppi\n", r->w_mm,
           r->output_ppi);
    return -1;
  }
  if(lines <= 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: h %g mm rounds to 0 lines at %g ppi\n", r->h_mm,
           r->output_ppi);
    return -1;
  }
  if(ccd < 0) {
    if(ft_find_optics_positions(lens, scale, &ccd, &optic)) {
      sc_say(message, SC_MESSAGE_ERROR,
             "crop: %g ppi x bin %" PRId32
             " = optical scale %.0f; "
             "focus is known for %.0f..%.0f (or give -p)\n",
             r->output_ppi, bin, scale, FT_CURVE_TRUSTED_MIN_SCALE_PPI,
             FT_SCALE_MAX_PPI);
      return -1;
    }
    ccd += r->focus_offset_steps;
    if(r->is_offset_on_ccd_only == false) optic += r->focus_offset_steps;
  }
  if(sc_are_positions_ok(ccd, optic, message) == false) return -1;
  double cx = ft_get_ccd_pixel_from_holder_mm(holder, r->x_across_mm, scale,
                                              lens->ccd_centre_pixel);
  if(is_on_ccd_and_not_nan(cx, r->w_mm / MM_PER_INCH * scale) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: window runs off the CCD at this scale\n");
    return -1;
  }
  *ccd_out = ccd;
  *lens_out = optic;
  return 0;
}
