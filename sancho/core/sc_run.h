/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_RUN_H
#define SC_RUN_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_holder.h"
#include "ft_holder_code.h"
#include "ft_progress.h"
#include "sancho.h"
#include "sc_commands.h"
#include "sc_stream.h"

typedef enum {
  SC_TEMPLATE_PREVIEW,
  SC_TEMPLATE_2000,
  SC_TEMPLATE_1000,
  SC_TEMPLATE_3F
} sc_scan_template;

void sc_copy_scan_template(
  sc_scan_template which,
  uint8_t scan_descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES],
  uint8_t end_descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES]);

typedef void sc_progress_function(void* context, const ft_progress* event);

#define SC_RUN_KEEP_DESCRIPTOR_VALUE (-1)

typedef struct sc_held_start {
  uint32_t line, line_field;
  bool is_focus_read_first;
  uint32_t task_id;
} sc_held_start;

typedef struct sc_scan_request {
  const char* name;
  const char* what;
  const uint8_t* scan_descriptor;
  const uint8_t* end_descriptor;
  int64_t ccd_steps_or_keep, lens_steps;
  int32_t ccd_centre_pixel_or_0;
  int32_t lamp_level_or_keep;
  int64_t start_line_or_keep;
  int64_t lines_the_drum_starts_before_line_0;
  int64_t wanted_lines_or_0_for_window;
  uint8_t line_period_byte_or_0_to_leave_it;
  uint32_t resolution_before_the_drum_slowed_or_0;
  uint32_t first_line_before_the_drum_slowed;
  uint32_t hold_before_calibration_ms;
  uint32_t first_hold_ms;
  bool is_calibration_reused;
  bool are_motor_positions_wanted;
  const sc_held_start* held_start_or_null;
  sc_atomic_flag* abort;
  sc_progress_function* progress;
  void* progress_context;
  const ft_holder* holder;
} sc_scan_request;

typedef void sc_table_sink(void* context,
                           const uint8_t* faulty_pixel_table_or_null,
                           uint32_t table_bytes);

typedef int32_t sc_scan_step(void* context);

typedef void sc_scan_close(void* context);

typedef int32_t sc_image_begin(void* context, int64_t wanted_lines,
                               uint16_t line_bytes);

typedef void sc_image_end(void* context, int64_t kept_lines,
                          int64_t wanted_lines, uint16_t line_bytes);

#define SC_RUN_DARK_LINES 200
#define SC_RUN_WHITE_LINES 50
#define SC_RUN_CALIBRATION_LINES (SC_RUN_DARK_LINES + SC_RUN_WHITE_LINES)
#define SC_RUN_PROGRESS_LINES 50
#define SC_RUN_CALIBRATION_TOTAL_BE16_OFFSET 52
#define SC_RUN_FLEXCOLOR_CALIBRATION_TOTAL 230
#define SC_RUN_NO_CALIBRATION_MOVING 10
#define SC_RUN_BIN_OFFSET 51
#define SC_RUN_BIN_DIVIDER_OFFSET 55
#define SC_RUN_BIN_TIMES_BIN_DIVIDER 12
#define SC_RUN_SEEK_TIMEOUT_MS 60000
#define SC_RUN_FOCUS_READING_LINES 4
#define SC_RUN_LINES_WHILE_HELD_AT_MOST 200000
#define SC_RUN_RING_LINES_PER_BIN 76

struct sc_scan_result;

typedef int32_t sc_scan_begin(void* context, const uint8_t* descriptor_as_sent,
                              const struct sc_scan_result* result);

typedef struct sc_scan_sinks {
  void* context;
  sc_table_sink* faulty_pixels;
  sc_scan_step* calibration_begin;
  sc_line_sink* calibration_line;
  sc_scan_close* calibration_end;
  sc_image_begin* image_begin;
  sc_line_sink* image_line;
  sc_image_end* image_end;
  sc_flood_hook* hook;
  sc_scan_begin* scan_begin;
  void* preview_memory_or_null;
} sc_scan_sinks;

typedef struct sc_scan_result {
  uint8_t descriptor_after_set_window[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  uint32_t resolution_ppi_x10000, first_line, pixels_per_line, window_lines;
  uint16_t line_bytes;
  int64_t wanted_lines_after_cap, kept_lines;
  bool has_image_flood_run;
  bool is_calibration_reused;
  uint32_t calibrated_by_task_or_0_for_this_one;
  uint8_t line_period_byte;
  int32_t ccd_centre_pixel_or_0;
  ft_holder_code_outcome holder_code_outcome;
  uint16_t holder_code_or_0;
  const char* previewed_holder_id_or_null;
} sc_scan_result;

int32_t sc_run_scan(io_scanner_handle scanner, const sc_scan_request* request,
                    const sc_scan_sinks* sinks,
                    sc_scan_result* result_zeroed_first,
                    const sc_message_target* message_or_null);

bool sc_run_is_window_held(void);

typedef struct sc_held_step {
  int64_t ccd_steps, lens_steps;
  uint32_t focus_line, first_line, lines;
  uint32_t calibrated_by_task_or_0_for_this_one;
  sc_atomic_flag* abort;
  sc_progress_function* progress;
  void* progress_context;
} sc_held_step;

int32_t sc_run_read_focus_in_held_window(
  io_scanner_handle scanner, const sc_held_step* step,
  const sc_scan_sinks* sinks, sc_scan_result* result,
  const sc_message_target* message_or_null);

int32_t sc_run_scan_held_window(io_scanner_handle scanner,
                                const sc_held_step* step,
                                const sc_scan_sinks* sinks,
                                sc_scan_result* result,
                                const sc_message_target* message_or_null);

void sc_run_end_held_window(io_scanner_handle scanner,
                            const sc_message_target* message_or_null);

void sc_run_reset_session(void);

#endif
