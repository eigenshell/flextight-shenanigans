/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SCAN_H
#define SC_SCAN_H

#include <stdint.h>

#include "sancho.h"

/* The scanner side of one scan pass, as FlexColor does it for previews,
 * crops and each 3f frame (sessions 5-6): scan descriptor -> hold ->
 * 200 calibration lines -> carriage move (sc_wait_move) -> 50 lines ->
 * move to the start line -> line flood (sc_stream.h) -> end descriptor
 * x2. The caller strings these together and owns the files. */

/* the lamp level byte of a descriptor (0: keep, 1..255: set) */
#define SC_LAMP_OFFSET 76
/* an end descriptor is its scan descriptor with these bytes zeroed */
#define SC_END_ZERO_FIRST 8
#define SC_END_ZERO_END 53
/* sc_wait_start_line's answer when the carriage never got there */
#define SC_START_LINE_TIMED_OUT (-100)

/* Copies scan into scan_out with the -p / -l overrides applied, and makes
 * the matching end descriptor in end_out (the end descriptor carries the
 * optics and lamp too, bytes 53 on).
 * ccd, lens  CCD/lens positions; ccd < 0 keeps the template's pair
 * lamp       lamp level 0..255; < 0 keeps the template's */
void sc_apply_scan_overrides(const uint8_t* scan, int64_t ccd, int64_t lens,
                             int32_t lamp, uint8_t* scan_out, uint8_t* end_out);

/* Holds before calibration until hold_ms after start_ms, polling every
 * 265 ms and reporting status changes. 0, or -1 when a poll failed. */
int32_t sc_hold(uint32_t start_ms, uint32_t hold_ms,
                sc_message_function* message);

/* After the calibration lines: waits (up to 90 s) for the carriage at
 * the start line; the flood starts on DATA READY (1060) or busy -> idle.
 * Returns the last status: 0x1060 or 0x0000 when it got there, else a
 * negative transport code or SC_START_LINE_TIMED_OUT. */
int32_t sc_wait_start_line(sc_message_function* message);

#endif
