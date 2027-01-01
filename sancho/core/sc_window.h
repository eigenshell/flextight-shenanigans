/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_WINDOW_H
#define SC_WINDOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_line_period.h"
#include "ft_progress.h"
#include "sancho.h"
#include "sc_run.h"

#define SC_UM_PER_INCH 25400
#define SC_WINDOW_Y_MAX_UM 232000
#define SC_WINDOW_PPI_MIN 525
#define SC_WINDOW_PPI_MAX FT_FIRMWARE_PPI_MAX
#define SC_WINDOW_ALL_LINES 0

typedef enum {
  SC_WINDOW_SCANNED = 0,
  SC_WINDOW_FAILED = 1,
  SC_WINDOW_REFUSED = 2,
  SC_WINDOW_INVALID_HOLDER = 3,
  SC_WINDOW_UNRECOGNIZED_HOLDER = 4,
  SC_WINDOW_BARCODE_PASS_FAILED = 5,
  SC_WINDOW_REFUSED_AFTER_BARCODE_PASS = 6
} sc_window_outcome;

typedef struct sc_task_context {
  sc_atomic_flag* abort_flag_or_null;
  int32_t lamp_level_or_keep;
  uint32_t first_hold_ms;
  bool is_calibration_reused;
  const ft_lens* lens;
  const sc_scan_sinks* sinks;
  sc_progress_function* progress;
  void* progress_context;
  const sc_message_target* message;
  const char* holder_id;
  bool is_single_pass;
  const char* strip_label_or_null;
  uint32_t task_id;
  uint32_t client_keeps_calibrations_from_task_or_0;
} sc_task_context;

typedef struct sc_window {
  int32_t x_um, w_um;
  int32_t y_um, h_um;
  int32_t ppi;
  int32_t bin;
  int64_t focus_offset;
  int32_t exposure_x100_or_0_for_stock;
} sc_window;

typedef struct sc_window_fields {
  uint32_t resolution;
  uint32_t bin;
  uint32_t first_pixel, first_line;
  uint32_t pixels, lines;
  int64_t ccd, lens;
  int32_t ccd_centre_pixel;
  uint8_t line_period_byte_or_0_to_leave_it;
  bool is_drum_slowed_to_the_line_period;
} sc_window_fields;

typedef struct sc_fields_scan {
  const char* name;
  const char* what;
  sc_window_fields fields;
  int64_t keep_lines;
  uint32_t hold_ms;
  bool is_window_held;
  bool is_focus_read_first;
  uint32_t held_line;
} sc_fields_scan;

ft_line_period_setting sc_get_window_line_period_setting(
  const sc_window_fields* fields);

const ft_lens* sc_get_lens_of_the_connected_scanner(
  const ft_lens* stored, const sc_message_target* message_or_null);

int32_t sc_plan_window(const sc_window* window, const ft_lens* lens,
                       const ft_holder* holder, sc_window_fields* fields,
                       const sc_message_target* message);

int32_t sc_scan_unchecked_descriptor(
  io_scanner_handle scanner,
  const sc_scan_request* captured_template_or_checked_request,
  const sc_task_context* context, sc_scan_result* result);

int32_t sc_scan_fields(io_scanner_handle scanner,
                       const sc_fields_scan* scan_placed_by_its_caller,
                       const sc_task_context* context, sc_scan_result* result);

sc_window_outcome sc_scan_window(io_scanner_handle scanner,
                                 const sc_window* window, int64_t keep_lines,
                                 uint32_t hold_ms,
                                 const sc_task_context* context,
                                 sc_scan_result* result);

sc_window_outcome sc_read_window_focus(io_scanner_handle scanner,
                                       const sc_window* window,
                                       int32_t focus_y_um, uint32_t hold_ms,
                                       const sc_task_context* context,
                                       sc_scan_result* result);

size_t sc_get_preview_memory_bytes(void);

sc_window_outcome sc_scan_preview(io_scanner_handle scanner, int64_t keep_lines,
                                  uint32_t hold_ms,
                                  const sc_task_context* context,
                                  sc_scan_result* result);

#endif
