/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_DRUM_H
#define SC_DRUM_H

#include <stdbool.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_commands.h"
#include "sc_thread.h"

#define SC_DRUM_UNITS_PER_INCH_X10 288008
#define SC_DRUM_LOWEST_TARGET 2
#define SC_DRUM_HIGHEST_TARGET 337000
#define SC_OPTICS_APPROACH_STEPS 1500
#define SC_DRUM_SPEED_STOCK 16
#define SC_DRUM_SPEED_GENTLE 4
#define SC_DRUM_ROLL_BACK_UNITS 1701
#define SC_FLUSH_SETTLE_MS 130

typedef struct sc_optics_position {
  int64_t ccd, lens;
} sc_optics_position;

int64_t sc_get_drum_zero_units(
  const uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES]);

int64_t sc_get_drum_units_of_line(int64_t zero_units, int64_t line,
                                  uint32_t resolution_ppi_x10000);

int32_t sc_drum_stop(io_scanner_handle scanner,
                     const sc_message_target* message);

int32_t sc_drum_go_to_and_hold(io_scanner_handle scanner, int64_t target_units,
                               sc_atomic_flag* abort,
                               const sc_message_target* message);

int32_t sc_drum_go_forward_to_and_hold(io_scanner_handle scanner,
                                       int64_t target_units,
                                       sc_atomic_flag* abort,
                                       const sc_message_target* message);

int32_t sc_drum_restore_stock_speed(io_scanner_handle scanner,
                                    const sc_message_target* message);

int32_t sc_drum_run_at_scan_speed(io_scanner_handle scanner,
                                  const sc_message_target* message);

int32_t sc_move_optics_ending_downward(io_scanner_handle scanner,
                                       const sc_optics_position* from_or_null,
                                       const sc_optics_position* to,
                                       sc_atomic_flag* abort,
                                       const sc_message_target* message);

int32_t sc_flush_the_lines_so_far(io_scanner_handle scanner,
                                  const sc_message_target* message);

#endif
