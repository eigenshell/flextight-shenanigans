/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_safety.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_geom.h"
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
  if(line_period_byte <= SC_LINE_PERIOD_BYTE_STOCK)
    return SC_LINE_PERIOD_STRETCH_ONE_X10000;
  int64_t unit_tenths_ns = unit_tenths_ns_per_pixel * pixels_per_line;
  int64_t stock =
    get_line_time_tenths_ns(SC_LINE_PERIOD_BYTE_STOCK, unit_tenths_ns);
  int64_t longer = get_line_time_tenths_ns(line_period_byte, unit_tenths_ns);
  int64_t rounding = is_rounded_up ? stock - 1 : stock / 2;
  return (uint32_t)((longer * SC_LINE_PERIOD_STRETCH_ONE_X10000 + rounding) /
                    stock);
}

uint32_t sc_get_line_period_stretch_x10000(uint8_t line_period_byte,
                                           uint32_t pixels_per_line) {
  return get_stretch_x10000(line_period_byte, pixels_per_line,
                            LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_AT_BIN_12,
                            false);
}

uint32_t sc_get_line_period_stretch_bound_x10000(uint8_t line_period_byte,
                                                 uint32_t pixels_per_line) {
  if(line_period_byte <= SC_LINE_PERIOD_BYTE_STOCK)
    return SC_LINE_PERIOD_STRETCH_ONE_X10000;
  uint32_t units_above_stock =
    (uint32_t)line_period_byte - SC_LINE_PERIOD_BYTE_STOCK;
  uint32_t floor_whatever_the_width =
    SC_LINE_PERIOD_STRETCH_ONE_X10000 +
    units_above_stock * SC_LINE_PERIOD_STRETCH_FLOOR_PER_UNIT_X10000;
  uint32_t grown_with_the_width = get_stretch_x10000(
    line_period_byte, pixels_per_line,
    LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_WITH_15_PERCENT_MARGIN, true);
  return grown_with_the_width > floor_whatever_the_width
           ? grown_with_the_width
           : floor_whatever_the_width;
}

int32_t sc_find_line_period_byte_for_exposure(uint32_t exposure_x100,
                                              uint32_t pixels_per_line,
                                              uint8_t* line_period_byte) {
  *line_period_byte = SC_LINE_PERIOD_BYTE_STOCK;
  if(exposure_x100 <= FT_EXPOSURE_STOCK_X100) return 0;
  if(exposure_x100 > FT_EXPOSURE_MAX_MEASURED_LINEAR_X100) return -1;
  int64_t unit_tenths_ns =
    (int64_t)LINE_PERIOD_UNIT_TENTHS_NS_PER_PIXEL_AT_BIN_12 * pixels_per_line;
  if(unit_tenths_ns <= 0) return -1;
  int64_t stock =
    get_line_time_tenths_ns(SC_LINE_PERIOD_BYTE_STOCK, unit_tenths_ns);
  int64_t wanted_extra_tenths_ns =
    stock * (int64_t)exposure_x100 / FT_EXPOSURE_STOCK_X100 -
    BIN_12_LINE_TIME_AT_BYTE_0_TENTHS_NS;
  int64_t byte = (wanted_extra_tenths_ns + unit_tenths_ns / 2) / unit_tenths_ns;
  if(byte > LINE_PERIOD_BYTE_MAX) return -1;
  if(byte <= SC_LINE_PERIOD_BYTE_STOCK) return 0;
  *line_period_byte = (uint8_t)byte;
  return 0;
}

int32_t sc_fit_window_in_holder(const sc_drum_travel* travel,
                                uint32_t* lines_out,
                                const sc_message_target* message) {
  int64_t holder_lines =
    ft_get_holder_end_line(travel->resolution_field_ppi_x10000);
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
    travel->line_period_byte, travel->pixels_per_line);
  int64_t lines_the_stretch_allows =
    lines_left * SC_LINE_PERIOD_STRETCH_ONE_X10000 / stretch;
  if(lines_the_stretch_allows <= 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "line-period byte %u: no line fits before the holder end\n",
           (unsigned)travel->line_period_byte);
    return -1;
  }
  *lines_out = travel->window_lines;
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

int32_t sc_get_crop_bin(const sc_crop_window* window) {
  if(window->bin_or_0_fastest == 0)
    return ft_get_bin_for_ppi(window->output_ppi);
  if(window->bin_or_0_fastest > 0 &&
     ft_is_bin_usable(window->output_ppi, (uint32_t)window->bin_or_0_fastest))
    return window->bin_or_0_fastest;
  double scale = window->output_ppi * window->bin_or_0_fastest;
  bool has_explicit_positions = window->ccd_steps_or_curve >= 0;
  if(has_explicit_positions &&
     window->bin_or_0_fastest >= 1 &&
     SC_RUN_BIN_TIMES_BIN_DIVIDER % window->bin_or_0_fastest == 0 &&
     scale >= FT_EXPLICIT_POSITIONS_MIN_SCALE_PPI - 1e-6 &&
     scale <= FT_SCALE_MAX_PPI + 1e-6)
    return window->bin_or_0_fastest;
  return -1;
}

static bool is_within_and_not_nan(double value, double min, double max) {
  return value >= min && value <= max;
}

static bool is_inside_crop_area_and_not_nan(const sc_crop_window* window) {
  return window->x_across_mm >= 0 &&
         window->w_mm > 0 &&
         window->x_across_mm + window->w_mm <= SC_CROP_X_MAX_MM &&
         window->y_along_mm >= 0 &&
         window->h_mm > 0 &&
         window->y_along_mm + window->h_mm <= SC_CROP_Y_MAX_MM;
}

static bool is_on_ccd_and_not_nan(double first_ccd_pixel,
                                  double width_ccd_pixels) {
  return first_ccd_pixel >= FT_CCD_PIXEL_AT_WINDOW_X_0 &&
         first_ccd_pixel + width_ccd_pixels <=
           FT_CCD_PIXEL_AT_WINDOW_X_0 + FT_CCD_PIXELS_READ;
}

int32_t sc_check_crop(const sc_crop_window* window, const ft_lens* lens,
                      int64_t* ccd_out, int64_t* lens_out,
                      const sc_message_target* message) {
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
  if(is_inside_crop_area_and_not_nan(r) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: window outside the holder area FlexColor "
           "scanned (x+w <= 32 mm, y+h <= 231 mm)\n");
    return -1;
  }
  int32_t bin = sc_get_crop_bin(r);
  if(bin < 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: bin %" PRId32
           " not usable at %g ppi (the optics ppi x "
           "bin must be %.0f..%.0f)\n",
           r->bin_or_0_fastest, r->output_ppi, FT_CURVE_TRUSTED_MIN_SCALE_PPI,
           FT_SCALE_MAX_PPI);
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
  double cx = ft_get_ccd_pixel_from_mm(r->x_across_mm, scale);
  if(is_on_ccd_and_not_nan(cx, r->w_mm / MM_PER_INCH * scale) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "crop: window runs off the CCD at this scale\n");
    return -1;
  }
  *ccd_out = ccd;
  *lens_out = optic;
  return 0;
}
