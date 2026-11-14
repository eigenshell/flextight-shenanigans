/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MOTION_H
#define SC_MOTION_H

#include <stdint.h>

#include "sancho.h"

/* Carriage moves: the idle descriptor with its resolution field patched
 * (FlexColor's own monitor heartbeat), and park (FlexColor's shutdown
 * descriptor, verbatim). Every move waits until the scanner is idle. */

/* the resolution field (ppi x 10000, big-endian u32) in a descriptor */
#define SC_POSITION_OFFSET 10
/* the highest resolution field FlexColor ever sent (6300 ppi) */
#define SC_POSITION_MAX 63000000
/* sc_wait_settled's answer when the scanner never went idle */
#define SC_NOT_SETTLED (-100)

/* The resolution field of an 84-byte descriptor. */
int32_t sc_descriptor_position(const uint8_t* descriptor);
/* Writes position into the resolution field of descriptor. */
void sc_set_descriptor_position(uint8_t* descriptor, int32_t position);

/* Waits until the scanner reports idle (poll 0000) after a command that
 * may take a moment to start: a 0000 only counts once something else was
 * seen, or after 3 s of uninterrupted 0000. Reports status changes only.
 * Returns 0, a negative transport code (the poll failed), or
 * SC_NOT_SETTLED after timeout_ms. */
int32_t sc_wait_settled(uint32_t timeout_ms, sc_message_function* message);

/* Polls (265 ms, like FlexColor) until the carriage move that follows a
 * calibration batch is over: idle, and at least min_ms since the call.
 * what names the wait in the timeout message. 0, or -1 (poll failed or
 * timeout_ms passed). */
int32_t sc_wait_move(uint32_t min_ms, uint32_t timeout_ms, const char* what,
                     sc_message_function* message);

/* Absolute move to position (refused outside 0..SC_POSITION_MAX), then
 * settle; why is shown in the message. 0, or -1. */
int32_t sc_move_to(int64_t position, const char* why,
                   sc_message_function* message);

/* Rest position: FlexColor's shutdown descriptor, then settle. 0, or -1. */
int32_t sc_park(sc_message_function* message);

/* steps relative moves of delta each (steps < 1 counts as 1; refused
 * beyond 50 steps or outside +/-5000000 per step, and a delta of 0).
 * Parks first when the position is not known yet. Stops before the next
 * step once *abort is set. 0, or -1. */
int32_t sc_move_by(int64_t delta, int32_t steps, volatile int* abort,
                   sc_message_function* message);

#endif
