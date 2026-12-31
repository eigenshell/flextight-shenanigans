/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_window.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_preview.h"
#include "sc_commands.h"
#include "sc_holder_code.h"
#include "sc_internal.h"
#include "sc_motion.h"
#include "sc_run.h"
#include "sc_safety.h"
#include "sc_scan.h"
#include "sc_task.h"

#define FIRST_LINE_BE32_OFFSET 18
#define LINES_BE32_OFFSET 26
#define RESOLUTION_PER_PPI FT_RESOLUTION_FIELD_PER_PPI
#define READ_EXT_MAX_BYTES 60000
#define BYTES_PER_PIXEL 6
#define CCD_FIRST_PIXEL 144
#define REFERENCE_SCALE_PPI 6000
#define REFERENCE_PIXELS_PER_STEP 30
#define UM_PER_REFERENCE_STEP 127
#define FOCUS_OFFSET_MAX FT_SCAN_LENS_MAX_STEPS
#define FOCUS_LINES_OF_ITS_OWN_WINDOW 64
#define DUMP_BYTES_PER_ROW 28
#define DUMP_TEXT_MAX 512
#define LAMP_MAX 255
#define PREVIEW_BIN 12
#define PREVIEW_WHAT_MAX 48

typedef struct optics_fraction {
  int64_t scale_a, scale_b, scale_c;
  int64_t axis_d, axis_e, axis_f;
} optics_fraction;

static const optics_fraction OPTICS_1500_2000 = {
  .scale_a = 1853875,
  .scale_b = 7,
  .scale_c = 1875000,
  .axis_d = 5137625,
  .axis_e = 19,
  .axis_f = 1250,
};
static const optics_fraction OPTICS_2000_3150 = {
  .scale_a = 5690150,
  .scale_b = 19,
  .scale_c = 5750000,
  .axis_d = 1922630,
  .axis_e = -9,
  .axis_f = 460,
};
static const optics_fraction OPTICS_NOMINAL = {
  .scale_a = 1,
  .scale_b = 0,
  .scale_c = 1,
  .axis_d = 4118,
  .axis_e = 0,
  .axis_f = 1,
};
#define OPTICS_SECOND_POINT_PPI 2000
#define OPTICS_NOMINAL_FROM_PPI 3150

static const optics_fraction* find_optics(int64_t scale_ppi) {
  if(scale_ppi >= OPTICS_NOMINAL_FROM_PPI) return &OPTICS_NOMINAL;
  if(scale_ppi <= OPTICS_SECOND_POINT_PPI) return &OPTICS_1500_2000;
  return &OPTICS_2000_3150;
}

static int64_t divide_rounding_down(int64_t numerator, int64_t denominator) {
  int64_t quotient = numerator / denominator;
  if(numerator % denominator != 0 && (numerator < 0) != (denominator < 0)) {
    quotient--;
  }
  return quotient;
}

typedef struct ccd_position {
  int64_t whole_pixels;
  int64_t fraction_numerator;
  int64_t fraction_denominator;
} ccd_position;

static ccd_position get_ccd_position(int64_t drum_x_um, int64_t scale_ppi) {
  const optics_fraction* optics = find_optics(scale_ppi);
  int64_t ref_minus_axis =
    optics->axis_f * (REFERENCE_PIXELS_PER_STEP * drum_x_um +
                      CCD_FIRST_PIXEL * UM_PER_REFERENCE_STEP) -
    UM_PER_REFERENCE_STEP * (optics->axis_d + optics->axis_e * scale_ppi);
  int64_t per = UM_PER_REFERENCE_STEP *
                optics->axis_f *
                optics->scale_c *
                REFERENCE_SCALE_PPI;
  int64_t magnified =
    ref_minus_axis *
    (scale_ppi * (optics->scale_a + optics->scale_b * scale_ppi));
  int64_t axis_past_first = optics->axis_d +
                            optics->axis_e * scale_ppi -
                            CCD_FIRST_PIXEL * optics->axis_f;
  int64_t axis_whole = divide_rounding_down(axis_past_first, optics->axis_f);
  int64_t axis_rest = axis_past_first - axis_whole * optics->axis_f;
  int64_t numerator = axis_rest * (per / optics->axis_f) + magnified;
  int64_t numerator_whole = divide_rounding_down(numerator, per);
  ccd_position position;
  position.whole_pixels = axis_whole + numerator_whole;
  position.fraction_numerator = numerator - numerator_whole * per;
  position.fraction_denominator = per;
  return position;
}

static int64_t get_first_pixel(const ccd_position* position, int64_t bin) {
  int64_t doubled = 2 * position->whole_pixels + bin;
  int64_t divisor = 2 * bin;
  int64_t quotient = divide_rounding_down(doubled, divisor);
  int64_t left = doubled - quotient * divisor;
  if(2 * position->fraction_numerator >=
     (divisor - left) * position->fraction_denominator)
    quotient++;
  return quotient;
}

static bool is_window_on_ccd(int64_t drum_x_um, int64_t w_um,
                             int64_t scale_ppi) {
  ccd_position position = get_ccd_position(drum_x_um, scale_ppi);
  if(position.whole_pixels < 0) return false;
  int64_t width = w_um * scale_ppi;
  int64_t width_whole = width / SC_UM_PER_INCH;
  int64_t width_rest = width % SC_UM_PER_INCH;
  int64_t end_whole = position.whole_pixels + width_whole;
  if(end_whole > FT_CCD_PIXELS_READ) return false;
  if(end_whole == FT_CCD_PIXELS_READ) {
    return position.fraction_numerator == 0 && width_rest == 0;
  }
  if(end_whole == FT_CCD_PIXELS_READ - 1) {
    return position.fraction_numerator <=
           (SC_UM_PER_INCH - width_rest) *
             (position.fraction_denominator / SC_UM_PER_INCH);
  }
  return true;
}

static int32_t get_window_bin(const sc_window* window,
                              double scale_ceiling_ppi) {
  if(window->bin == 0)
    return ft_get_bin_for_ppi((double)window->ppi, scale_ceiling_ppi);
  if(window->bin < 0) return -1;
  if(ft_is_bin_usable((double)window->ppi, (uint32_t)window->bin,
                      scale_ceiling_ppi)) {
    return window->bin;
  }
  return -1;
}

static bool is_window_over_the_scale_ceiling(const sc_window* window,
                                             double scale_ceiling_ppi) {
  if(window->bin == 0) return window->ppi > scale_ceiling_ppi;
  return window->bin > 0 &&
         sc_is_bin_dividing_12((uint32_t)window->bin) &&
         (double)window->ppi * window->bin > scale_ceiling_ppi;
}

static int64_t add_widened(int32_t start, int32_t length) {
  return (int64_t)start + length;
}

static uint32_t field_checked_within_uint32(int64_t value_checked_above) {
  return (uint32_t)value_checked_above;
}

ft_line_period_setting sc_get_window_line_period_setting(
  const sc_window_fields* fields) {
  ft_line_period_setting setting = {fields->bin, fields->pixels};
  return setting;
}

typedef struct drum_placement {
  uint32_t resolution_field;
  uint32_t first_line_field;
} drum_placement;

static int32_t place_the_drum(const sc_window_fields* fields,
                              drum_placement* placement,
                              const sc_message_target* message) {
  placement->resolution_field = fields->resolution;
  placement->first_line_field = fields->first_line;
  if(fields->is_drum_slowed_to_the_line_period == false) return 0;
  uint32_t stretch = sc_get_line_period_stretch_x10000(
    fields->line_period_byte_or_0_to_leave_it,
    sc_get_window_line_period_setting(fields));
  uint32_t resolution_field =
    ft_get_stretched_drum_field(fields->resolution, stretch);
  if(ft_is_drum_resolution_field_within_reach(resolution_field) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: a x%.4f slower drum needs %.0f ppi in the resolution "
           "field, past the %d ppi the firmware was ever given\n",
           stretch / (double)SC_LINE_PERIOD_STRETCH_ONE_X10000,
           resolution_field / (double)RESOLUTION_PER_PPI, SC_WINDOW_PPI_MAX);
    return -1;
  }
  placement->resolution_field = resolution_field;
  placement->first_line_field =
    ft_get_stretched_drum_field(fields->first_line, stretch);
  return 0;
}

static int32_t refuse_a_window_the_slower_drum_would_cap(
  const sc_window_fields* fields, const drum_placement* placement,
  const ft_holder* holder, const sc_message_target* message) {
  sc_drum_travel travel;
  travel.first_line = placement->first_line_field;
  travel.lines_the_drum_starts_before_line_0 = 0;
  travel.window_lines = fields->lines;
  travel.line_period_setting = sc_get_window_line_period_setting(fields);
  travel.resolution_field_ppi_x10000 = placement->resolution_field;
  travel.line_period_byte = fields->line_period_byte_or_0_to_leave_it;
  travel.holder_end_lines =
    ft_get_holder_end_lines(holder, placement->resolution_field);
  sc_unslowed_window unslowed = {fields->resolution, fields->first_line,
                                 fields->lines};
  travel.lines_the_slowed_fields_may_round_past_the_end =
    sc_get_lines_the_slowed_fields_may_round_past_the_end(&unslowed, holder);
  uint32_t lines_that_fit = 0;
  if(sc_fit_window_in_holder(&travel, &lines_that_fit, NULL) == 0 &&
     lines_that_fit == fields->lines) {
    return 0;
  }
  uint32_t stretch_bound = sc_get_line_period_stretch_bound_x10000(
    travel.line_period_byte, travel.line_period_setting);
  sc_say(message, SC_MESSAGE_ERROR,
         "window: lines %" PRIu32 "..%" PRIu32
         " run past the holder end on a drum up to x%.4f slower; "
         "end the window earlier or scan it without exposure\n",
         fields->first_line, fields->first_line + fields->lines,
         stretch_bound / (double)SC_LINE_PERIOD_STRETCH_ONE_X10000);
  return -1;
}

static int32_t plan_exposure(const sc_window* window, const ft_holder* holder,
                             sc_window_fields* fields,
                             const sc_message_target* message) {
  fields->line_period_byte_or_0_to_leave_it = 0;
  fields->is_drum_slowed_to_the_line_period = false;
  int32_t exposure = window->exposure_x100_or_0_for_stock;
  if(exposure == 0 || exposure == FT_EXPOSURE_STOCK_X100) return 0;
  uint8_t line_period_byte = SC_LINE_PERIOD_BYTE_STOCK;
  if(exposure < FT_EXPOSURE_STOCK_X100 ||
     sc_find_line_period_byte_for_exposure(
       (uint32_t)exposure, sc_get_window_line_period_setting(fields),
       &line_period_byte) != 0) {
    sc_say(
      message, SC_MESSAGE_ERROR,
      "window: exposure x%.2f is outside the measured line times "
      "(x1.00..x%.2f at bin 1, %u..%u px; this window: bin %" PRIu32
      ", %" PRIu32 " px)\n",
      exposure / (double)FT_EXPOSURE_STOCK_X100,
      FT_EXPOSURE_MAX_MEASURED_LINEAR_X100 / (double)FT_EXPOSURE_STOCK_X100,
      FT_LINE_PERIOD_BIN_1_PIXELS_MIN, FT_LINE_PERIOD_BIN_1_PIXELS_MAX,
      fields->bin, fields->pixels);
    return -1;
  }
  if(line_period_byte == SC_LINE_PERIOD_BYTE_STOCK) return 0;
  fields->line_period_byte_or_0_to_leave_it = line_period_byte;
  fields->is_drum_slowed_to_the_line_period = true;
  drum_placement placement;
  if(place_the_drum(fields, &placement, message) != 0) return -1;
  return refuse_a_window_the_slower_drum_would_cap(fields, &placement, holder,
                                                   message);
}

static int64_t trim_the_rounding_past_the_holder_end(const sc_window* window,
                                                     const ft_holder* holder,
                                                     int64_t first_line,
                                                     int64_t rounded_lines,
                                                     int64_t holder_lines) {
  int64_t end_um = add_widened(window->y_um, window->h_um);
  bool is_box_past_the_end = end_um > ft_get_holder_end_um(holder);
  if(is_box_past_the_end || first_line + rounded_lines <= holder_lines) {
    return rounded_lines;
  }
  return holder_lines - first_line;
}

int32_t sc_plan_window(const sc_window* window, const ft_lens* lens,
                       const ft_holder* holder, sc_window_fields* fields,
                       const sc_message_target* message) {
  if(window->ppi < SC_WINDOW_PPI_MIN || window->ppi > SC_WINDOW_PPI_MAX) {
    sc_say(message, SC_MESSAGE_ERROR, "window: ppi %d..%d\n", SC_WINDOW_PPI_MIN,
           SC_WINDOW_PPI_MAX);
    return -1;
  }
  int64_t x_end = add_widened(window->x_um, window->w_um);
  int64_t y_end = add_widened(window->y_um, window->h_um);
  int32_t width_um = ft_get_holder_width_um(holder);
  if(window->x_um < 0 ||
     window->w_um <= 0 ||
     window->y_um < 0 ||
     window->h_um <= 0 ||
     y_end > SC_WINDOW_Y_MAX_UM) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: outside the holder area FlexColor scanned "
           "(x+w <= %" PRId32 " um, y+h <= %d um)\n",
           width_um, SC_WINDOW_Y_MAX_UM);
    return -1;
  }
  if(x_end > width_um) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: x+w %" PRId64 " um past %s's %" PRId32 " um\n", x_end,
           holder->id, width_um);
    return -1;
  }
  double scale_ceiling_ppi = ft_get_holder_scale_ceiling_ppi(holder);
  int32_t bin = get_window_bin(window, scale_ceiling_ppi);
  if(bin < 0 && is_window_over_the_scale_ceiling(window, scale_ceiling_ppi)) {
    int64_t smallest_bin = window->bin == 0 ? 1 : window->bin;
    sc_say(message, SC_MESSAGE_ERROR,
           "window: optical scale %" PRId64 " over %s's %.0f\n",
           window->ppi * smallest_bin, holder->id, scale_ceiling_ppi);
    return -1;
  }
  if(bin < 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: bin %" PRId32 " not usable at %" PRId32
           " ppi (the optics ppi x bin must be %.0f..%.0f)\n",
           window->bin, window->ppi, FT_CURVE_TRUSTED_MIN_SCALE_PPI,
           scale_ceiling_ppi);
    return -1;
  }
  int64_t ppi = window->ppi;
  int64_t scale = ppi * bin;
  int64_t pixels = ft_get_window_pixels_from_um(window->w_um, ppi);
  if(pixels * BYTES_PER_PIXEL > READ_EXT_MAX_BYTES) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: line too long for one ReadExt\n");
    return -1;
  }
  int64_t ccd;
  int64_t lens_position;
  if(ft_find_optics_positions(lens, (double)scale, &ccd, &lens_position) != 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: no focus for optical scale %" PRId64 "\n", scale);
    return -1;
  }
  if(window->focus_offset < -FOCUS_OFFSET_MAX ||
     window->focus_offset > FOCUS_OFFSET_MAX) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: focus offset %" PRId64 " out of range\n",
           window->focus_offset);
    return -1;
  }
  ccd += window->focus_offset;
  lens_position += window->focus_offset;
  if(sc_are_positions_ok(ccd, lens_position, message) == false) return -1;
  int64_t drum_x_um = window->x_um + ft_get_holder_across_offset_um(holder);
  if(is_window_on_ccd(drum_x_um, window->w_um, scale) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: runs off the CCD at this scale\n");
    return -1;
  }
  ccd_position position = get_ccd_position(drum_x_um, scale);
  int64_t first_pixel = get_first_pixel(&position, bin);
  int64_t first_line = ft_get_window_pixels_from_um(window->y_um, ppi);
  uint32_t resolution = field_checked_within_uint32(ppi * RESOLUTION_PER_PPI);
  int64_t holder_lines = ft_get_holder_end_lines(holder, resolution);
  int64_t lines = trim_the_rounding_past_the_holder_end(
    window, holder, first_line, ft_get_window_pixels_from_um(window->h_um, ppi),
    holder_lines);
  bool do_the_rounded_fields_run_off_the_ccd =
    first_pixel < 0 || (first_pixel + pixels) * bin > FT_CCD_PIXELS_READ;
  if(do_the_rounded_fields_run_off_the_ccd) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: pixels %" PRId64 "..%" PRId64 " x bin %" PRId32
           " run off the CCD\n",
           first_pixel, first_pixel + pixels, bin);
    return -1;
  }
  if(pixels <= 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: w %" PRId32 " um rounds to 0 pixels at %" PRId32 " ppi\n",
           window->w_um, window->ppi);
    return -1;
  }
  if(lines <= 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: h %" PRId32 " um rounds to 0 lines at %" PRId32 " ppi\n",
           window->h_um, window->ppi);
    return -1;
  }
  if(first_line + lines > holder_lines) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: lines %" PRId64 "..%" PRId64
           " past the holder end (%" PRId64 " lines at %" PRId64 " ppi)\n",
           first_line, first_line + lines, holder_lines, ppi);
    return -1;
  }
  fields->resolution = resolution;
  fields->bin = field_checked_within_uint32(bin);
  fields->first_pixel = field_checked_within_uint32(first_pixel);
  fields->first_line = field_checked_within_uint32(first_line);
  fields->pixels = field_checked_within_uint32(pixels);
  fields->lines = field_checked_within_uint32(lines);
  fields->ccd = ccd;
  fields->lens = lens_position;
  return plan_exposure(window, holder, fields, message);
}

static bool is_lamp_ok(const sc_task_context* context) {
  if(context->lamp_level_or_keep <= LAMP_MAX) return true;
  sc_say(context->message, SC_MESSAGE_ERROR,
         "lamp %" PRId32 " outside 0..%d (< 0 keeps it)\n",
         context->lamp_level_or_keep, LAMP_MAX);
  return false;
}

int32_t sc_scan_unchecked_descriptor(io_scanner_handle scanner,
                                     const sc_scan_request* request,
                                     const sc_task_context* context,
                                     sc_scan_result* result) {
  memset(result, 0, sizeof *result);
  if(context->abort_flag_or_null != NULL &&
     sc_atomic_flag_is_set(context->abort_flag_or_null)) {
    sc_say(context->message, SC_MESSAGE_OUT,
           "interrupted: not starting another scan\n");
    return -1;
  }
  if(is_lamp_ok(context) == false) return -1;
  sc_scan_request run = *request;
  run.lamp_level_or_keep = context->lamp_level_or_keep;
  run.first_hold_ms = context->first_hold_ms;
  run.is_calibration_reused = context->is_calibration_reused;
  run.abort = context->abort_flag_or_null;
  run.progress = context->progress;
  run.progress_context = context->progress_context;
  run.holder = request->holder != NULL ? request->holder
                                       : ft_find_holder(context->holder_id);
  return sc_run_scan(scanner, &run, context->sinks, result, context->message);
}

static size_t length_written(int snprintf_answer) {
  return snprintf_answer < 0 ? 0 : (size_t)snprintf_answer;
}

static void say_descriptor(const char* name, const uint8_t* descriptor,
                           const sc_message_target* message) {
  char text[DUMP_TEXT_MAX];
  size_t length =
    length_written(snprintf(text, sizeof text, "%s descriptor:", name));
  for(uint32_t index = 0; index < SC_SET_WINDOW_DESCRIPTOR_BYTES; index++) {
    if(length < sizeof text) {
      const char* before = index % DUMP_BYTES_PER_ROW != 0 ? " " : "\n  ";
      length += length_written(snprintf(text + length, sizeof text - length,
                                        "%s%02x", before, descriptor[index]));
    }
  }
  if(length < sizeof text) {
    snprintf(text + length, sizeof text - length, "\n");
  }
  sc_say(message, SC_MESSAGE_OUT, "%s", text);
}

static uint64_t get_line_bytes_widened(uint32_t pixels) {
  return (uint64_t)pixels * BYTES_PER_PIXEL;
}

int32_t sc_scan_fields(io_scanner_handle scanner, const sc_fields_scan* scan,
                       const sc_task_context* context, sc_scan_result* result) {
  uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t unused_end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  const sc_window_fields* fields = &scan->fields;
  const sc_message_target* message = context->message;

  memset(result, 0, sizeof *result);
  if(is_lamp_ok(context) == false) return -1;
  if(sc_is_bin_dividing_12(fields->bin) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "%s: bin %" PRIu32 " is not one of 1, 2, 3, 4, 6, 12\n", scan->name,
           fields->bin);
    return -1;
  }
  if(fields->pixels == 0) {
    sc_say(message, SC_MESSAGE_ERROR, "%s: 0 pixels per line\n", scan->name);
    return -1;
  }
  if(fields->lines == 0) {
    sc_say(message, SC_MESSAGE_ERROR, "%s: 0 lines\n", scan->name);
    return -1;
  }
  if(get_line_bytes_widened(fields->pixels) > READ_EXT_MAX_BYTES) {
    sc_say(message, SC_MESSAGE_ERROR, "%s: line too long for one ReadExt\n",
           scan->name);
    return -1;
  }
  if(sc_are_positions_ok(fields->ccd, fields->lens, message) == false) {
    return -1;
  }
  drum_placement placement;
  if(place_the_drum(fields, &placement, message) != 0) return -1;
  sc_copy_scan_template(SC_TEMPLATE_2000, descriptor, unused_end);
  ft_write_big_endian32(descriptor, SC_RESOLUTION_FIELD_BE32_OFFSET,
                        placement.resolution_field);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_FIRST_PIXEL_BE32_OFFSET,
                        fields->first_pixel);
  ft_write_big_endian32(descriptor, FIRST_LINE_BE32_OFFSET,
                        placement.first_line_field);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_PIXELS_BE32_OFFSET,
                        fields->pixels);
  ft_write_big_endian32(descriptor, LINES_BE32_OFFSET, fields->lines);
  uint32_t ccd_inside_safe_range = (uint32_t)fields->ccd;
  uint32_t lens_inside_safe_range = (uint32_t)fields->lens;
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_CCD_BE32_OFFSET,
                        ccd_inside_safe_range);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_LENS_BE32_OFFSET,
                        lens_inside_safe_range);
  uint32_t bin_dividing_12 = fields->bin;
  descriptor[SC_RUN_BIN_OFFSET] = (uint8_t)bin_dividing_12;
  descriptor[SC_RUN_BIN_DIVIDER_OFFSET] =
    (uint8_t)(SC_RUN_BIN_TIMES_BIN_DIVIDER / bin_dividing_12);
  memcpy(end, descriptor, sizeof end);
  memset(end + SC_END_DESCRIPTOR_ZEROED_FIRST, 0,
         SC_END_DESCRIPTOR_ZEROED_END - SC_END_DESCRIPTOR_ZEROED_FIRST);
  say_descriptor(scan->name, descriptor, context->message);
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = scan->name;
  request.what = scan->what;
  request.scan_descriptor = descriptor;
  request.end_descriptor = end;
  request.ccd_steps_or_keep = fields->ccd;
  request.lens_steps = fields->lens;
  request.start_line_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  request.wanted_lines_or_0_for_window = scan->keep_lines;
  request.line_period_byte_or_0_to_leave_it =
    fields->line_period_byte_or_0_to_leave_it;
  request.hold_before_calibration_ms = scan->hold_ms;
  if(fields->is_drum_slowed_to_the_line_period) {
    request.resolution_before_the_drum_slowed_or_0 = fields->resolution;
    request.first_line_before_the_drum_slowed = fields->first_line;
  }
  sc_held_start held_start;
  if(scan->is_window_held) {
    sc_window_fields at_the_held_line = *fields;
    at_the_held_line.first_line = scan->held_line;
    if(place_the_drum(&at_the_held_line, &placement, message) != 0) return -1;
    held_start.line = scan->held_line;
    held_start.line_field = placement.first_line_field;
    held_start.is_focus_read_first = scan->is_focus_read_first;
    held_start.task_id = context->task_id;
    request.held_start_or_null = &held_start;
  }
  return sc_scan_unchecked_descriptor(scanner, &request, context, result);
}

const ft_lens* sc_get_lens_of_the_connected_scanner(
  const ft_lens* stored, const sc_message_target* message_or_null) {
  char connected[SC_SCANNER_ID_LENGTH + 1];
  if(sc_is_another_scanner_connected(stored->scanner_id_or_empty, connected) ==
     false) {
    return stored;
  }
  sc_say(message_or_null, SC_MESSAGE_OUT, SC_OF_ANOTHER_SCANNER_FORMAT "\n",
         "focus.txt", stored->scanner_id_or_empty, connected);
  return &ft_lens_default;
}

static const ft_holder* find_holder_saying_why_not(
  const char* id, const sc_message_target* message) {
  char reason[FT_HOLDER_REASON_MAX];
  if(ft_check_holder(id, reason) != 0) {
    sc_say(message, SC_MESSAGE_ERROR, "%s\n", reason);
    return NULL;
  }
  return ft_find_holder(id);
}

static sc_window_outcome plan_window_scan(const sc_window* window,
                                          uint32_t hold_ms,
                                          const sc_task_context* context,
                                          sc_fields_scan* scan) {
  memset(scan, 0, sizeof *scan);
  if(is_lamp_ok(context) == false) return SC_WINDOW_REFUSED;
  const ft_holder* holder =
    find_holder_saying_why_not(context->holder_id, context->message);
  if(holder == NULL) return SC_WINDOW_INVALID_HOLDER;
  const ft_lens* lens =
    sc_get_lens_of_the_connected_scanner(context->lens, context->message);
  if(sc_plan_window(window, lens, holder, &scan->fields, context->message) !=
     0) {
    return SC_WINDOW_REFUSED;
  }
  scan->name = "crop";
  scan->what = "synthesized crop";
  scan->hold_ms = hold_ms;
  return SC_WINDOW_SCANNED;
}

typedef struct held_scan {
  sc_window_fields fields;
  char holder_id[FT_HOLDER_ID_MAX];
  char strip_label[SC_TASK_NAME_MAX];
  uint32_t calibrated_by_task;
  uint32_t used_by_task;
} held_scan;

static held_scan g_held_scan;

static const char* get_strip_label(const sc_task_context* context) {
  return context->strip_label_or_null != NULL ? context->strip_label_or_null
                                              : "";
}

static void remember_what_is_held(const sc_window_fields* fields,
                                  const sc_task_context* context) {
  g_held_scan.fields = *fields;
  snprintf(g_held_scan.holder_id, sizeof g_held_scan.holder_id, "%s",
           context->holder_id);
  snprintf(g_held_scan.strip_label, sizeof g_held_scan.strip_label, "%s",
           get_strip_label(context));
  g_held_scan.calibrated_by_task = context->task_id;
  g_held_scan.used_by_task = context->task_id;
}

static bool can_the_held_window_serve(const sc_window_fields* fields,
                                      const sc_task_context* context) {
  const sc_window_fields* held = &g_held_scan.fields;
  uint32_t kept_from = context->client_keeps_calibrations_from_task_or_0;
  bool does_client_hold_its_calibration =
    context->task_id == g_held_scan.used_by_task ||
    (kept_from != 0 && kept_from <= g_held_scan.calibrated_by_task);
  return context->is_single_pass &&
         sc_run_is_window_held() &&
         does_client_hold_its_calibration &&
         strcmp(g_held_scan.holder_id, context->holder_id) == 0 &&
         strcmp(g_held_scan.strip_label, get_strip_label(context)) == 0 &&
         held->resolution == fields->resolution &&
         held->bin == fields->bin &&
         held->first_pixel == fields->first_pixel &&
         held->pixels == fields->pixels &&
         held->line_period_byte_or_0_to_leave_it ==
           fields->line_period_byte_or_0_to_leave_it;
}

static bool does_the_drum_stop_before_the_holder_end(
  const sc_window_fields* fields, const sc_task_context* context) {
  int64_t holder_lines = ft_get_holder_end_lines(
    ft_find_holder(context->holder_id), fields->resolution);
  int64_t lines_the_ring_may_run_ahead =
    (int64_t)SC_RUN_RING_LINES_PER_BIN * fields->bin;
  return (int64_t)fields->first_line +
           fields->lines +
           lines_the_ring_may_run_ahead <=
         holder_lines;
}

static sc_held_step make_held_step(const sc_window_fields* fields,
                                   uint32_t focus_line,
                                   const sc_task_context* context) {
  sc_held_step step;
  step.ccd_steps = fields->ccd;
  step.lens_steps = fields->lens;
  step.focus_line = focus_line;
  step.first_line = fields->first_line;
  step.lines = fields->lines;
  step.calibrated_by_task_or_0_for_this_one =
    context->task_id == g_held_scan.used_by_task
      ? 0
      : g_held_scan.calibrated_by_task;
  g_held_scan.used_by_task = context->task_id;
  step.abort = context->abort_flag_or_null;
  step.progress = context->progress;
  step.progress_context = context->progress_context;
  return step;
}

sc_window_outcome sc_scan_window(io_scanner_handle scanner,
                                 const sc_window* window, int64_t keep_lines,
                                 uint32_t hold_ms,
                                 const sc_task_context* context,
                                 sc_scan_result* result) {
  sc_fields_scan scan;
  memset(result, 0, sizeof *result);
  sc_window_outcome planned = plan_window_scan(window, hold_ms, context, &scan);
  if(planned != SC_WINDOW_SCANNED) return planned;
  scan.keep_lines = keep_lines;
  int32_t scanned;
  scan.is_window_held =
    context->is_single_pass &&
    does_the_drum_stop_before_the_holder_end(&scan.fields, context);
  scan.held_line = scan.fields.first_line;
  if(scan.is_window_held && can_the_held_window_serve(&scan.fields, context)) {
    sc_held_step step =
      make_held_step(&scan.fields, scan.fields.first_line, context);
    scanned = sc_run_scan_held_window(scanner, &step, context->sinks, result,
                                      context->message);
  } else {
    scanned = sc_scan_fields(scanner, &scan, context, result);
    if(scanned == 0 && scan.is_window_held)
      remember_what_is_held(&scan.fields, context);
  }
  return scanned == 0 ? SC_WINDOW_SCANNED : SC_WINDOW_FAILED;
}

sc_window_outcome sc_read_window_focus(io_scanner_handle scanner,
                                       const sc_window* window,
                                       int32_t focus_y_um, uint32_t hold_ms,
                                       const sc_task_context* context,
                                       sc_scan_result* result) {
  sc_fields_scan scan;
  memset(result, 0, sizeof *result);
  sc_window_outcome planned = plan_window_scan(window, hold_ms, context, &scan);
  if(planned != SC_WINDOW_SCANNED) return planned;
  int64_t focus_line = ft_get_window_pixels_from_um(focus_y_um, window->ppi);
  int64_t lines_into_the_frame = focus_line - scan.fields.first_line;
  if(lines_into_the_frame < 0 || lines_into_the_frame >= scan.fields.lines) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "focus: %" PRId32 " um is outside the window\n", focus_y_um);
    return SC_WINDOW_REFUSED;
  }
  scan.held_line = field_checked_within_uint32(focus_line);
  sc_window_fields at_the_focus = scan.fields;
  at_the_focus.first_line = scan.held_line;
  at_the_focus.lines = SC_RUN_FOCUS_READING_LINES;
  scan.is_window_held =
    does_the_drum_stop_before_the_holder_end(&at_the_focus, context);
  scan.is_focus_read_first = true;
  int32_t read;
  if(scan.is_window_held == false) {
    int64_t lines_left = scan.fields.lines - lines_into_the_frame;
    at_the_focus.lines =
      field_checked_within_uint32(lines_left < FOCUS_LINES_OF_ITS_OWN_WINDOW
                                    ? lines_left
                                    : FOCUS_LINES_OF_ITS_OWN_WINDOW);
    scan.fields = at_the_focus;
    read = sc_scan_fields(scanner, &scan, context, result);
  } else if(can_the_held_window_serve(&scan.fields, context)) {
    sc_held_step step = make_held_step(&scan.fields, scan.held_line, context);
    read = sc_run_read_focus_in_held_window(scanner, &step, context->sinks,
                                            result, context->message);
  } else {
    read = sc_scan_fields(scanner, &scan, context, result);
    if(read == 0) remember_what_is_held(&scan.fields, context);
  }
  return read == 0 ? SC_WINDOW_SCANNED : SC_WINDOW_FAILED;
}

static void say_holder_code(const sc_scan_result* result,
                            const sc_message_target* message) {
  switch(result->holder_code_outcome) {
    case FT_HOLDER_CODE_NOT_TRIED:
      break;
    case FT_HOLDER_CODE_FOUND: {
      const char* name =
        ft_find_flexcolor_holder_name(result->holder_code_or_0);
      sc_say(message, SC_MESSAGE_OUT, "holder code: %04X (%s)\n",
             result->holder_code_or_0, name != NULL ? name : "not FlexColor's");
      break;
    }
    case FT_HOLDER_CODE_TOO_FEW_LINES:
      sc_say(message, SC_MESSAGE_OUT, "holder code: none read\n");
      break;
    case FT_HOLDER_CODE_CONFLICT:
      sc_say(message, SC_MESSAGE_OUT,
             "holder code: lines disagree, none taken\n");
      break;
  }
}

static const ft_holder THE_BARCODE_PASS_ENDS_AT_LINE_0 = {.id = FT_HOLDER_AUTO,
                                                          .end_mm = 0};

size_t sc_get_preview_memory_bytes(void) {
  return sizeof(sc_holder_code_filter);
}

static double read_descriptor_ppi(const uint8_t* descriptor) {
  return ft_read_big_endian32(descriptor, SC_RESOLUTION_FIELD_BE32_OFFSET) /
         (double)RESOLUTION_PER_PPI;
}

static sc_window_outcome scan_the_barcode_lead(io_scanner_handle scanner,
                                               uint32_t hold_ms,
                                               const sc_task_context* context,
                                               sc_scan_result* result) {
  sc_holder_code_filter* filter = context->sinks->preview_memory_or_null;
  uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  int64_t ccd;
  int64_t lens_position;
  sc_copy_scan_template(SC_TEMPLATE_PREVIEW, descriptor, end);
  double ppi = read_descriptor_ppi(descriptor);
  const ft_lens* lens =
    sc_get_lens_of_the_connected_scanner(context->lens, context->message);
  if(ft_find_optics_positions(lens, ppi * PREVIEW_BIN, &ccd, &lens_position) !=
     0) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "barcode pass: no focus for optical scale %.0f\n",
           ppi * PREVIEW_BIN);
    return SC_WINDOW_REFUSED;
  }
  if(sc_are_positions_ok(ccd, lens_position, context->message) == false) {
    return SC_WINDOW_REFUSED;
  }
  if(ft_extend_preview_for_holder_code(descriptor, end) != 0) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "barcode pass: drum position below the barcode's lead\n");
    return SC_WINDOW_REFUSED;
  }
  int64_t lead_lines = ft_get_holder_code_lead_lines(ppi);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_LINES_BE32_OFFSET,
                        (uint32_t)lead_lines);
  sc_start_lead_only_holder_code_filter(filter, ppi);
  sc_task_context filtered = *context;
  filtered.sinks = &filter->sinks;
  filtered.progress = NULL;
  filtered.progress_context = NULL;
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = "barcode pass";
  request.what = "the holder code";
  request.scan_descriptor = descriptor;
  request.end_descriptor = end;
  request.ccd_steps_or_keep = ccd;
  request.lens_steps = lens_position;
  request.start_line_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  request.lines_the_drum_starts_before_line_0 = lead_lines;
  request.hold_before_calibration_ms = hold_ms;
  request.holder = &THE_BARCODE_PASS_ENDS_AT_LINE_0;
  int32_t scanned =
    sc_scan_unchecked_descriptor(scanner, &request, &filtered, result);
  sc_finish_holder_code_filter(filter, result);
  say_holder_code(result, context->message);
  if(scanned != 0) return SC_WINDOW_BARCODE_PASS_FAILED;
  return SC_WINDOW_SCANNED;
}

static sc_window_outcome find_holder_id_by_its_code(
  io_scanner_handle scanner, uint32_t hold_ms, const sc_task_context* context,
  const char** holder_id, uint16_t* code_read) {
  sc_scan_result code_result;
  sc_window_outcome read =
    scan_the_barcode_lead(scanner, hold_ms, context, &code_result);
  if(read != SC_WINDOW_SCANNED) return read;
  if(code_result.holder_code_outcome != FT_HOLDER_CODE_FOUND) {
    return SC_WINDOW_UNRECOGNIZED_HOLDER;
  }
  *code_read = code_result.holder_code_or_0;
  *holder_id = ft_find_holder_id_by_code(code_result.holder_code_or_0);
  if(*holder_id == NULL) return SC_WINDOW_UNRECOGNIZED_HOLDER;
  return SC_WINDOW_SCANNED;
}

static void say_if_the_preview_read_another_code(
  uint16_t barcode_pass_code, const sc_scan_result* preview,
  const sc_message_target* message) {
  bool is_same_code = preview->holder_code_outcome == FT_HOLDER_CODE_FOUND &&
                      preview->holder_code_or_0 == barcode_pass_code;
  if(is_same_code) return;
  char pass_text[FT_HOLDER_CODE_TEXT_BYTES];
  char preview_text[FT_HOLDER_CODE_TEXT_BYTES];
  ft_format_holder_code(FT_HOLDER_CODE_FOUND, barcode_pass_code, pass_text);
  ft_format_holder_code(preview->holder_code_outcome, preview->holder_code_or_0,
                        preview_text);
  sc_say(message, SC_MESSAGE_ERROR,
         "holder code: the barcode pass read %s, the preview read %s\n",
         pass_text, preview_text);
}

static bool is_auto(const char* holder_id) {
  return holder_id != NULL && strcmp(holder_id, FT_HOLDER_AUTO) == 0;
}

static sc_window_outcome refused_preview(bool is_autodetect) {
  return is_autodetect ? SC_WINDOW_REFUSED_AFTER_BARCODE_PASS
                       : SC_WINDOW_REFUSED;
}

sc_window_outcome sc_scan_preview(io_scanner_handle scanner, int64_t keep_lines,
                                  uint32_t hold_ms,
                                  const sc_task_context* context,
                                  sc_scan_result* result) {
  uint8_t template_scan[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t end[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  int64_t ccd;
  int64_t lens_position;
  memset(result, 0, sizeof *result);
  if(is_lamp_ok(context) == false) return SC_WINDOW_REFUSED;
  sc_holder_code_filter* filter = context->sinks->preview_memory_or_null;
  if(filter == NULL) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "preview: no memory to read the holder code\n");
    return SC_WINDOW_REFUSED;
  }
  const char* holder_id = context->holder_id;
  uint16_t barcode_pass_code = 0;
  bool is_autodetect = is_auto(holder_id);
  if(is_autodetect) {
    sc_window_outcome read = find_holder_id_by_its_code(
      scanner, hold_ms, context, &holder_id, &barcode_pass_code);
    if(read != SC_WINDOW_SCANNED) return read;
  }
  const ft_holder* holder =
    find_holder_saying_why_not(holder_id, context->message);
  if(holder == NULL) return SC_WINDOW_INVALID_HOLDER;
  sc_copy_scan_template(SC_TEMPLATE_PREVIEW, template_scan, end);
  const ft_lens* lens =
    sc_get_lens_of_the_connected_scanner(context->lens, context->message);
  if(ft_build_holder_preview_descriptor(template_scan, lens, holder, descriptor,
                                        &ccd, &lens_position) != 0) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "preview %s: no focus for optical scale %.0f\n", holder->id,
           holder->ppi * PREVIEW_BIN);
    return refused_preview(is_autodetect);
  }
  if(sc_are_positions_ok(ccd, lens_position, context->message) == false) {
    return refused_preview(is_autodetect);
  }
  if(ft_extend_preview_for_holder_code(descriptor, end) != 0) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "preview %s: drum position below the barcode's lead\n", holder->id);
    return refused_preview(is_autodetect);
  }
  double ppi = read_descriptor_ppi(descriptor);
  int64_t lead_lines = ft_get_holder_code_lead_lines(ppi);
  sc_start_holder_code_filter(filter, context->sinks, ppi);
  filter->previewed_holder_id_or_null = holder->id;
  sc_task_context filtered = *context;
  filtered.sinks = &filter->sinks;
  filtered.holder_id = holder->id;
  char what[PREVIEW_WHAT_MAX];
  snprintf(what, sizeof what, "%.7g ppi, whole holder", ppi);
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = "preview";
  request.are_motor_positions_wanted = true;
  request.what = what;
  request.scan_descriptor = descriptor;
  request.end_descriptor = end;
  request.ccd_steps_or_keep = ccd;
  request.lens_steps = lens_position;
  request.start_line_or_keep = SC_RUN_KEEP_DESCRIPTOR_VALUE;
  request.lines_the_drum_starts_before_line_0 = lead_lines;
  request.wanted_lines_or_0_for_window =
    keep_lines > 0 ? keep_lines + lead_lines : keep_lines;
  request.hold_before_calibration_ms = hold_ms;
  int32_t scanned =
    sc_scan_unchecked_descriptor(scanner, &request, &filtered, result);
  sc_finish_holder_code_filter(filter, result);
  result->previewed_holder_id_or_null = holder->id;
  say_holder_code(result, context->message);
  if(scanned != 0) return SC_WINDOW_FAILED;
  if(is_autodetect) {
    say_if_the_preview_read_another_code(barcode_pass_code, result,
                                         context->message);
  }
  return SC_WINDOW_SCANNED;
}
