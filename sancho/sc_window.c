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
#include "ft_plan.h"
#include "ft_preview.h"
#include "sc_commands.h"
#include "sc_holder_code.h"
#include "sc_internal.h"
#include "sc_motion.h"
#include "sc_run.h"
#include "sc_safety.h"
#include "sc_scan.h"

/* Descriptor geometry (big-endian u32 unless said), as ft/run_scan.c
 * decoded it from FlexColor's captures (session 6) */
#define FIRST_PIXEL_OFFSET 14
#define FIRST_LINE_OFFSET 18
#define PIXELS_OFFSET 22
#define LINES_OFFSET 26
/* u8: CCD pixels summed per output pixel */
#define BIN_OFFSET 51
/* u8: always 12 / bin in every capture */
#define BIN_DIVIDER_OFFSET 55
/* bin divides 12 (byte 55 = 12 / bin) */
#define BIN_BASE 12
/* the resolution field is ppi x 10000 */
#define RESOLUTION_PER_PPI 10000
/* one ReadExt carries at most this many bytes, 6 per pixel */
#define MAX_LINE_BYTES 60000
#define BYTES_PER_PIXEL 6
/* the CCD pixel under output pixel 0 of a line that starts at x = 0
 * (FT_CCD_FIRST_PIXEL, 144.0 in libft; test_window pins it) */
#define CCD_FIRST_PIXEL 144
/* the scale at which mm across are defined (ft_geom.c) */
#define REFERENCE_SCALE_PPI 6000
/* the holder's length in lines at 525 ppi (FT_PREVIEW_LINES_AT_525) */
#define HOLDER_LINES_AT_525 4795
#define HOLDER_LINES_PPI 525
/* a focus offset beyond the lens range can never be safe; refusing it
 * first keeps the sums below from overflowing */
#define FOCUS_OFFSET_MAX FT_LENS_MAX_STEPS
/* the descriptor dump: "<name> descriptor:", 3 rows of 28 bytes */
#define DUMP_BYTES_PER_ROW 28
#define DUMP_TEXT_MAX 512
/* the standard preview's optical scale (525 ppi x bin 12) */
#define PREVIEW_SCALE_PPI 6300
/* lines between two progress reports (ft's --progress cadence) */
#define PROGRESS_EVERY_LINES 50
/* the lamp byte's top level; 0 there means "keep the level", so a
 * larger value must never be cut to a byte */
#define LAMP_MAX 255

/* ft_geom.c's optics, as exact fractions of the nominal scale s (ppi x
 * bin, an integer here):
 *   effective scale = s * (a + b * s) / c
 *   optical axis    = (d + e * s) / f        (a CCD pixel)
 * ft_geom.c interpolates linearly between its measured points (1500,
 * 1491.5 / 1500, 4132.9), (2000, 1992.4 / 2000, 4140.5) and (3150, 1,
 * 4118); written out over common denominators that is: */
typedef struct optics_fraction {
  /* effective scale = s * (scale_a + scale_b * s) / scale_c */
  int64_t scale_a, scale_b, scale_c;
  /* optical axis = (axis_d + axis_e * s) / axis_f */
  int64_t axis_d, axis_e, axis_f;
} optics_fraction;

/* 1500 <= s <= 2000: ratio 2983/3000 + (s - 1500) * 28 / 7500000,
 * axis 4132.9 + (s - 1500) * 7.6 / 500 */
static const optics_fraction OPTICS_1500_2000 = {
  .scale_a = 1853875,
  .scale_b = 7,
  .scale_c = 1875000,
  .axis_d = 5137625,
  .axis_e = 19,
  .axis_f = 1250,
};
/* 2000 < s < 3150: ratio 4981/5000 + (s - 2000) * 19 / 5750000, axis
 * 4140.5 - (s - 2000) * 22.5 / 1150 */
static const optics_fraction OPTICS_2000_3150 = {
  .scale_a = 5690150,
  .scale_b = 19,
  .scale_c = 5750000,
  .axis_d = 1922630,
  .axis_e = -9,
  .axis_f = 460,
};
/* s >= 3150: the nominal model, axis FT_CCD_AXIS_PIXEL (4118) */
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

/* Rounds down, also for a negative numerator (C's / rounds toward 0). */
static int64_t divide_rounding_down(int64_t numerator, int64_t denominator) {
  int64_t quotient = numerator / denominator;
  if(numerator % denominator != 0 && (numerator < 0) != (denominator < 0)) {
    quotient--;
  }
  return quotient;
}

/* A CCD position past the first pixel, exactly: whole + rest / per. */
typedef struct ccd_position {
  /* whole CCD pixels past CCD_FIRST_PIXEL (negative: before it) */
  int64_t whole;
  /* the fraction's numerator, 0 <= rest < per */
  int64_t rest;
  /* the fraction's denominator */
  int64_t per;
} ccd_position;

/* ft_get_ccd_pixel_from_mm(x_um / 1000, s) - 144 as an exact fraction.
 * With ref = x_um * 30 / 127 + 144 (6000 px per inch = 30 px per 127 um)
 * and A the axis: cx - 144 = (A - 144) + (ref - A) * effective / 6000.
 * Callers keep 0 <= x_um <= SC_WINDOW_X_MAX_UM and 1500 <= s <= 6300:
 * then every product below stays under 4.3e18 (int64_t holds 9.2e18). */
static ccd_position get_ccd_position(int64_t x_um, int64_t scale_ppi) {
  const optics_fraction* optics = find_optics(scale_ppi);
  /* (ref - A) = ref_minus_axis / (127 * f) */
  int64_t ref_minus_axis =
    optics->axis_f * (30 * x_um + CCD_FIRST_PIXEL * 127) -
    127 * (optics->axis_d + optics->axis_e * scale_ppi);
  /* the magnified part, over per = 127 f c 6000 */
  int64_t per = 127 * optics->axis_f * optics->scale_c * REFERENCE_SCALE_PPI;
  int64_t magnified =
    ref_minus_axis *
    (scale_ppi * (optics->scale_a + optics->scale_b * scale_ppi));
  /* (A - 144) = whole part + axis_rest / f */
  int64_t axis_past_first = optics->axis_d +
                            optics->axis_e * scale_ppi -
                            CCD_FIRST_PIXEL * optics->axis_f;
  int64_t axis_whole = divide_rounding_down(axis_past_first, optics->axis_f);
  int64_t axis_rest = axis_past_first - axis_whole * optics->axis_f;
  /* both fractions over per (f divides per), then split again */
  int64_t numerator = axis_rest * (per / optics->axis_f) + magnified;
  int64_t numerator_whole = divide_rounding_down(numerator, per);
  ccd_position position;
  position.whole = axis_whole + numerator_whole;
  position.rest = numerator - numerator_whole * per;
  position.per = per;
  return position;
}

/* The first output pixel: (cx - 144) / bin rounded half up, exactly
 * (ft's (long)(... + 0.5); it lands one lower on a few exact ties where
 * the double falls 1 ulp short). */
static int64_t get_first_pixel(const ccd_position* position, int64_t bin) {
  /* floor((2 V + bin) / (2 bin)) with V = whole + rest / per */
  int64_t doubled = 2 * position->whole + bin;
  int64_t divisor = 2 * bin;
  int64_t quotient = divide_rounding_down(doubled, divisor);
  int64_t left = doubled - quotient * divisor;
  /* the fraction 2 rest / per (0..2) carries one more when it reaches
   * the rest of the divisor */
  if(2 * position->rest >= (divisor - left) * position->per) quotient++;
  return quotient;
}

/* um along (or a width) to lines (pixels) at ppi, rounded half up:
 * ft's (long)(mm / 25.4 * ppi + 0.5), exactly. */
static int64_t get_lines_from_um(int64_t um, int64_t ppi) {
  return (2 * um * ppi + SC_UM_PER_INCH) / (2 * SC_UM_PER_INCH);
}

/* sc_check_crop's "window on the CCD" at the nominal scale: cx >= 144
 * and cx + w * s / 25400 <= 144 + FT_CCD_PIXEL_COUNT, exactly. */
static bool is_window_on_ccd(int64_t x_um, int64_t w_um, int64_t scale_ppi) {
  ccd_position position = get_ccd_position(x_um, scale_ppi);
  if(position.whole < 0) return false;
  int64_t width = w_um * scale_ppi;
  int64_t width_whole = width / SC_UM_PER_INCH;
  int64_t width_rest = width % SC_UM_PER_INCH;
  int64_t end_whole = position.whole + width_whole;
  /* the two fractions add up to less than 2 pixels */
  if(end_whole > FT_CCD_PIXEL_COUNT) return false;
  if(end_whole == FT_CCD_PIXEL_COUNT) {
    return position.rest == 0 && width_rest == 0;
  }
  if(end_whole == FT_CCD_PIXEL_COUNT - 1) {
    /* rest / per <= (25400 - width_rest) / 25400; per is a multiple of
     * 25400 (127 x 200), so the right side is a whole number of 1/per */
    return position.rest <=
           (SC_UM_PER_INCH - width_rest) * (position.per / SC_UM_PER_INCH);
  }
  return true;
}

/* The window's bin: its own when usable, the fastest for 0; -1 when
 * not usable. */
static int32_t get_window_bin(const sc_window* window) {
  if(window->bin == 0) return ft_get_bin_for_ppi((double)window->ppi);
  if(window->bin < 0) return -1;
  /* safe: positive here */
  if(ft_is_bin_usable((double)window->ppi, (uint32_t)window->bin)) {
    return window->bin;
  }
  return -1;
}

int32_t sc_plan_window(const sc_window* window, const ft_lens* lens,
                       sc_window_fields* fields, sc_message_function* message) {
  if(window->ppi < SC_WINDOW_PPI_MIN || window->ppi > SC_WINDOW_PPI_MAX) {
    sc_say(message, SC_MESSAGE_ERROR, "window: ppi %d..%d\n", SC_WINDOW_PPI_MIN,
           SC_WINDOW_PPI_MAX);
    return -1;
  }
  /* 64-bit sums: x + w of two int32_t cannot overflow */
  int64_t x_end = (int64_t)window->x_um + window->w_um;
  int64_t y_end = (int64_t)window->y_um + window->h_um;
  if(window->x_um < 0 ||
     window->w_um <= 0 ||
     x_end > SC_WINDOW_X_MAX_UM ||
     window->y_um < 0 ||
     window->h_um <= 0 ||
     y_end > SC_WINDOW_Y_MAX_UM) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: outside the holder area FlexColor scanned "
           "(x+w <= %d um, y+h <= %d um)\n",
           SC_WINDOW_X_MAX_UM, SC_WINDOW_Y_MAX_UM);
    return -1;
  }
  int32_t bin = get_window_bin(window);
  if(bin < 0) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: bin %" PRId32 " not usable at %" PRId32
           " ppi (the optics ppi x bin must be %.0f..%.0f)\n",
           window->bin, window->ppi, FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI);
    return -1;
  }
  int64_t ppi = window->ppi;
  int64_t scale = ppi * bin;
  int64_t pixels = get_lines_from_um(window->w_um, ppi);
  if(pixels * BYTES_PER_PIXEL > MAX_LINE_BYTES) {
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
  if(is_window_on_ccd(window->x_um, window->w_um, scale) == false) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: runs off the CCD at this scale\n");
    return -1;
  }
  ccd_position position = get_ccd_position(window->x_um, scale);
  int64_t first_pixel = get_first_pixel(&position, bin);
  int64_t first_line = get_lines_from_um(window->y_um, ppi);
  int64_t lines = get_lines_from_um(window->h_um, ppi);
  /* the fields as sent: every CCD pixel read must exist (an exact tie
   * can round one pixel past what the check above measured) */
  if(first_pixel < 0 || (first_pixel + pixels) * bin > FT_CCD_PIXEL_COUNT) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: pixels %" PRId64 "..%" PRId64 " x bin %" PRId32
           " run off the CCD\n",
           first_pixel, first_pixel + pixels, bin);
    return -1;
  }
  /* a window narrower or shorter than half an output pixel would go out
   * as @22 = 0 or @26 = 0 */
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
  /* the crop path sends no start line, so sc_run_scan's holder check
   * never sees it: check the end here, in lines at this ppi */
  int64_t holder_lines = HOLDER_LINES_AT_525 * ppi / HOLDER_LINES_PPI;
  if(first_line + lines > holder_lines) {
    sc_say(message, SC_MESSAGE_ERROR,
           "window: lines %" PRId64 "..%" PRId64
           " past the holder end (%" PRId64 " lines at %" PRId64 " ppi)\n",
           first_line, first_line + lines, holder_lines, ppi);
    return -1;
  }
  /* safe: every value was range-checked above */
  fields->resolution = (uint32_t)(ppi * RESOLUTION_PER_PPI);
  fields->bin = (uint32_t)bin;
  fields->first_pixel = (uint32_t)first_pixel;
  fields->first_line = (uint32_t)first_line;
  fields->pixels = (uint32_t)pixels;
  fields->lines = (uint32_t)lines;
  fields->ccd = ccd;
  fields->lens = lens_position;
  return 0;
}

/* sc_scan_descriptor's report wrappers: the caller's own report, plus
 * the context's progress every PROGRESS_EVERY_LINES kept lines, tagged
 * by flood (FT_PROGRESS_CALIBRATION or FT_PROGRESS_LINES). */
typedef struct progress_report {
  /* the task's context (progress, progress_context) */
  const sc_task_context* context;
  /* the caller's reports, called after; NULL: none */
  sc_flood_report* report;
  sc_flood_report* calibration_report;
  /* handed to both */
  void* report_context;
} progress_report;

static void tell_progress(const progress_report* wrapper, ft_progress_type type,
                          int64_t kept, int64_t total, bool failed,
                          bool is_full_line) {
  const sc_task_context* task = wrapper->context;
  if(task->progress != NULL &&
     failed == false &&
     is_full_line &&
     (kept % PROGRESS_EVERY_LINES == 0 || kept == total)) {
    ft_progress event;
    memset(&event, 0, sizeof event);
    event.type = type;
    event.step = kept;
    event.total = total;
    task->progress(task->progress_context, &event);
  }
}

static void report_progress(void* context, int64_t kept, int64_t total,
                            bool failed, bool is_full_line) {
  const progress_report* wrapper = context;
  tell_progress(wrapper, FT_PROGRESS_LINES, kept, total, failed, is_full_line);
  if(wrapper->report != NULL) {
    wrapper->report(wrapper->report_context, kept, total, failed, is_full_line);
  }
}

static void report_calibration_progress(void* context, int64_t kept,
                                        int64_t total, bool failed,
                                        bool is_full_line) {
  const progress_report* wrapper = context;
  tell_progress(wrapper, FT_PROGRESS_CALIBRATION, kept, total, failed,
                is_full_line);
  if(wrapper->calibration_report != NULL) {
    wrapper->calibration_report(wrapper->report_context, kept, total, failed,
                                is_full_line);
  }
}

/* The context's lamp fits the lamp byte (< 0: keep the descriptor's);
 * otherwise says why. */
static bool is_lamp_ok(const sc_task_context* context) {
  if(context->lamp <= LAMP_MAX) return true;
  sc_say(context->message, SC_MESSAGE_ERROR,
         "lamp %" PRId32 " outside 0..%d (< 0 keeps it)\n", context->lamp,
         LAMP_MAX);
  return false;
}

int32_t sc_scan_descriptor(const sc_scan_request* request,
                           const sc_task_context* context,
                           sc_scan_result* result) {
  memset(result, 0, sizeof *result);
  if(context->abort != NULL && *context->abort != 0) {
    sc_say(context->message, SC_MESSAGE_OUT,
           "interrupted: not starting another scan\n");
    return -1;
  }
  if(is_lamp_ok(context) == false) return -1;
  sc_scan_request run = *request;
  run.lamp = context->lamp;
  run.first_hold_ms = context->first_hold_ms;
  run.image_hooks_on = context->image_hooks_on;
  run.is_calibration_reused = context->is_calibration_reused;
  run.abort = context->abort;

  progress_report wrapper;
  wrapper.context = context;
  wrapper.report = context->sinks->report;
  wrapper.calibration_report = context->sinks->calibration_report;
  wrapper.report_context = context->sinks->report_context;
  sc_scan_sinks sinks = *context->sinks;
  sinks.report = report_progress;
  sinks.calibration_report = report_calibration_progress;
  sinks.report_context = &wrapper;
  return sc_run_scan(&run, &sinks, result, context->message);
}

/* "<name> descriptor:" and the bytes, 28 per row, as ft printed it. */
static void say_descriptor(const char* name, const uint8_t* descriptor,
                           sc_message_function* message) {
  char text[DUMP_TEXT_MAX];
  int written = snprintf(text, sizeof text, "%s descriptor:", name);
  /* safe: snprintf answers at most the length it wanted */
  size_t length = written < 0 ? 0 : (size_t)written;
  for(uint32_t index = 0; index < SC_WINDOW_LENGTH; index++) {
    if(length < sizeof text) {
      const char* before = index % DUMP_BYTES_PER_ROW != 0 ? " " : "\n  ";
      written = snprintf(text + length, sizeof text - length, "%s%02x", before,
                         descriptor[index]);
      length += written < 0 ? 0 : (size_t)written;
    }
  }
  if(length < sizeof text) {
    snprintf(text + length, sizeof text - length, "\n");
  }
  sc_say(message, SC_MESSAGE_OUT, "%s", text);
}

int32_t sc_scan_fields(const sc_fields_scan* scan,
                       const sc_task_context* context, sc_scan_result* result) {
  uint8_t descriptor[SC_WINDOW_LENGTH];
  uint8_t end[SC_WINDOW_LENGTH];
  uint8_t unused_end[SC_WINDOW_LENGTH];
  const sc_window_fields* fields = &scan->fields;
  sc_message_function* message = context->message;

  memset(result, 0, sizeof *result);
  if(is_lamp_ok(context) == false) return -1;
  /* what goes out is checked here, whoever worked it out: bin divides
   * 12 (ft_plan.c's 12, 6, 4, 3, 2, 1) */
  if(fields->bin < 1 || fields->bin > BIN_BASE || BIN_BASE % fields->bin != 0) {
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
  /* safe: widened, so the product cannot wrap */
  if((uint64_t)fields->pixels * BYTES_PER_PIXEL > MAX_LINE_BYTES) {
    sc_say(message, SC_MESSAGE_ERROR, "%s: line too long for one ReadExt\n",
           scan->name);
    return -1;
  }
  /* a negative CCD would go out wrapped: here it is refused, never read
   * as "keep the descriptor's pair" */
  if(sc_are_positions_ok(fields->ccd, fields->lens, message) == false) {
    return -1;
  }
  sc_copy_scan_template(SC_TEMPLATE_2000, descriptor, unused_end);
  ft_write_big_endian32(descriptor, SC_POSITION_OFFSET, fields->resolution);
  ft_write_big_endian32(descriptor, FIRST_PIXEL_OFFSET, fields->first_pixel);
  ft_write_big_endian32(descriptor, FIRST_LINE_OFFSET, fields->first_line);
  ft_write_big_endian32(descriptor, PIXELS_OFFSET, fields->pixels);
  ft_write_big_endian32(descriptor, LINES_OFFSET, fields->lines);
  /* safe: sc_are_positions_ok kept both inside the safe range */
  ft_write_big_endian32(descriptor, FT_DESCRIPTOR_CCD_OFFSET,
                        (uint32_t)fields->ccd);
  ft_write_big_endian32(descriptor, FT_DESCRIPTOR_LENS_OFFSET,
                        (uint32_t)fields->lens);
  /* safe: bin divides 12 (checked above) */
  descriptor[BIN_OFFSET] = (uint8_t)fields->bin;
  descriptor[BIN_DIVIDER_OFFSET] = (uint8_t)(BIN_BASE / fields->bin);
  memcpy(end, descriptor, sizeof end);
  memset(end + SC_END_ZERO_FIRST, 0, SC_END_ZERO_END - SC_END_ZERO_FIRST);
  say_descriptor(scan->name, descriptor, context->message);
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = scan->name;
  request.what = scan->what;
  request.scan = descriptor;
  request.end = end;
  /* sc_run_scan applies the pair to the scan and the end descriptor */
  request.ccd = fields->ccd;
  request.lens = fields->lens;
  request.start_line = -1;
  request.wanted_lines = scan->keep_lines;
  request.hold_ms = scan->hold_ms;
  return sc_scan_descriptor(&request, context, result);
}

sc_window_outcome sc_scan_window(const sc_window* window, int64_t keep_lines,
                                 uint32_t hold_ms,
                                 const sc_task_context* context,
                                 sc_scan_result* result) {
  sc_fields_scan scan;
  memset(result, 0, sizeof *result);
  memset(&scan, 0, sizeof scan);
  if(is_lamp_ok(context) == false) return SC_WINDOW_REFUSED;
  if(sc_plan_window(window, context->lens, &scan.fields, context->message) !=
     0) {
    return SC_WINDOW_REFUSED;
  }
  scan.name = "crop";
  scan.what = "synthesized crop";
  scan.keep_lines = keep_lines;
  scan.hold_ms = hold_ms;
  if(sc_scan_fields(&scan, context, result) != 0) return SC_WINDOW_FAILED;
  return SC_WINDOW_SCANNED;
}

/* What the preview read off the holder, in its messages. */
static void say_holder_code(const sc_scan_result* result,
                            sc_message_function* message) {
  switch(result->holder_code_outcome) {
    case FT_HOLDER_CODE_NOT_READ:
      break;
    case FT_HOLDER_CODE_FOUND: {
      const char* name = ft_find_flexcolor_holder_name(result->holder_code);
      sc_say(message, SC_MESSAGE_OUT, "holder code: %04X (%s)\n",
             result->holder_code, name != NULL ? name : "not FlexColor's");
      break;
    }
    case FT_HOLDER_CODE_NO_CODE:
      sc_say(message, SC_MESSAGE_OUT, "holder code: none read\n");
      break;
    case FT_HOLDER_CODE_CONFLICT:
      sc_say(message, SC_MESSAGE_OUT,
             "holder code: lines disagree, none taken\n");
      break;
  }
}

sc_window_outcome sc_scan_preview(int64_t keep_lines, uint32_t hold_ms,
                                  const sc_task_context* context,
                                  sc_scan_result* result) {
  uint8_t template_scan[SC_WINDOW_LENGTH];
  uint8_t end[SC_WINDOW_LENGTH];
  uint8_t descriptor[SC_WINDOW_LENGTH];
  int64_t ccd;
  int64_t lens_position;
  memset(result, 0, sizeof *result);
  if(is_lamp_ok(context) == false) return SC_WINDOW_REFUSED;
  sc_copy_scan_template(SC_TEMPLATE_PREVIEW, template_scan, end);
  if(ft_build_standard_preview_descriptor(
       template_scan, context->lens, descriptor, &ccd, &lens_position) != 0) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "preview standard: no focus for optical scale %d\n",
           PREVIEW_SCALE_PPI);
    return SC_WINDOW_REFUSED;
  }
  if(sc_are_positions_ok(ccd, lens_position, context->message) == false) {
    return SC_WINDOW_REFUSED;
  }
  /* start on the holder's barcode: the scan and its end descriptor both
   * (the captured template's drum position is 24500, so this cannot
   * fail) */
  if(ft_extend_preview_for_holder_code(descriptor, end) != 0) {
    sc_say(context->message, SC_MESSAGE_ERROR,
           "preview standard: drum position below the barcode's lead\n");
    return SC_WINDOW_REFUSED;
  }
  /* the filter reads the code from the lead lines and hands the sinks
   * the stock preview; it is large, so static (one scan at a time) */
  static sc_holder_code_filter filter;
  double ppi = ft_read_big_endian32(descriptor, SC_POSITION_OFFSET) /
               (double)RESOLUTION_PER_PPI;
  sc_start_holder_code_filter(&filter, context->sinks, ppi);
  sc_task_context filtered = *context;
  filtered.sinks = &filter.sinks;
  sc_scan_request request;
  memset(&request, 0, sizeof request);
  request.name = "preview";
  request.what = "525 ppi, whole holder";
  request.scan = descriptor;
  request.end = end;
  request.ccd = ccd;
  request.lens = lens_position;
  request.start_line = -1;
  request.wanted_lines =
    keep_lines > 0 ? keep_lines + FT_HOLDER_CODE_LEAD_LINES : keep_lines;
  request.hold_ms = hold_ms;
  int32_t scanned = sc_scan_descriptor(&request, &filtered, result);
  sc_finish_holder_code_filter(&filter, result);
  say_holder_code(result, context->message);
  if(scanned != 0) return SC_WINDOW_FAILED;
  return SC_WINDOW_SCANNED;
}
