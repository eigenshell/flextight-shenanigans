/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SCAN_H
#define SC_SCAN_H

#include <stdint.h>

#include "sancho.h"

#define SC_LAMP_LEVEL_BYTE_OFFSET 76
#define SC_END_DESCRIPTOR_ZEROED_FIRST 8
#define SC_END_DESCRIPTOR_ZEROED_END 53
#define SC_START_LINE_TIMED_OUT (-100)

void sc_apply_scan_overrides(const uint8_t* scan,
                             int64_t ccd_or_minus_1_for_template, int64_t lens,
                             int32_t lamp_0_to_255_or_minus_1_for_template,
                             uint8_t* scan_out, uint8_t* end_out);

int32_t sc_hold(io_scanner_handle scanner, uint32_t start_ms,
                uint32_t hold_ms_after_start, const sc_message_target* message);

int32_t sc_wait_start_line(io_scanner_handle scanner,
                           const sc_message_target* message);

#endif
