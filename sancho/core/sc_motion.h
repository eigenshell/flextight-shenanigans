/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MOTION_H
#define SC_MOTION_H

#include <stdint.h>

#include "sancho.h"
#include "sc_commands.h"
#include "sc_thread.h"

#define SC_RESOLUTION_FIELD_BE32_OFFSET 10
#define SC_FLEXCOLOR_HIGHEST_RESOLUTION_FIELD_6300_PPI 63000000
#define SC_POSITION_MAX SC_FLEXCOLOR_HIGHEST_RESOLUTION_FIELD_6300_PPI
#define SC_NOT_SETTLED (-100)

void sc_copy_idle_window(
  uint8_t descriptor_out[SC_SET_WINDOW_DESCRIPTOR_BYTES]);

int32_t sc_wait_settled(io_scanner_handle scanner, uint32_t timeout_ms,
                        const sc_message_target* message);

int32_t sc_wait_move(io_scanner_handle scanner, uint32_t min_ms_since_call,
                     uint32_t timeout_ms,
                     const char* wait_name_for_timeout_message,
                     const sc_message_target* message);

int32_t sc_move_to(io_scanner_handle scanner, int64_t position_0_to_max,
                   const char* why_for_message,
                   const sc_message_target* message);

int32_t sc_park(io_scanner_handle scanner, const sc_message_target* message);

int32_t sc_move_by(io_scanner_handle scanner, int64_t delta_per_step,
                   int32_t steps_below_1_count_as_1,
                   sc_atomic_flag* abort_before_next_step,
                   const sc_message_target* message);

#endif
