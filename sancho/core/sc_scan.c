/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_scan.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_preview.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"

#define HOLD_POLL_MS 265
#define START_LINE_POLL_MS 150
#define START_LINE_TIMEOUT_MS 90000
#define IDLE_WITHOUT_A_MOVE_MEANS_IT_ENDED_BEFORE_THE_FIRST_LOOK_MS 2000
#define STATUS_DATA_READY 0x1060

void sc_apply_scan_overrides(const uint8_t* scan, int64_t ccd, int64_t lens,
                             int32_t lamp_0_to_255_or_minus_1,
                             uint8_t* scan_out, uint8_t* end_out) {
  memcpy(scan_out, scan, SC_SET_WINDOW_DESCRIPTOR_BYTES);
  if(ccd >= 0) {
    ft_write_big_endian32(scan_out, FT_SET_WINDOW_CCD_BE32_OFFSET, ccd);
    ft_write_big_endian32(scan_out, FT_SET_WINDOW_LENS_BE32_OFFSET, lens);
  }
  if(lamp_0_to_255_or_minus_1 >= 0) {
    scan_out[SC_LAMP_LEVEL_BYTE_OFFSET] = (uint8_t)lamp_0_to_255_or_minus_1;
  }
  memcpy(end_out, scan_out, SC_SET_WINDOW_DESCRIPTOR_BYTES);
  memset(end_out + SC_END_DESCRIPTOR_ZEROED_FIRST, 0,
         SC_END_DESCRIPTOR_ZEROED_END - SC_END_DESCRIPTOR_ZEROED_FIRST);
}

int32_t sc_hold(io_scanner_handle scanner, uint32_t start_ms, uint32_t hold_ms,
                const sc_message_target* message) {
  int32_t last = -1;
  while(io_monotonic_ms() - start_ms < hold_ms) {
    int32_t status = sc_poll_scanner_ready(scanner);
    if(status < 0) {
      sc_say(message, SC_MESSAGE_OUT, "poll: %s\n",
             io_describe_last_failure(status));
      return -1;
    }
    if(status != last) {
      sc_say(message, SC_MESSAGE_OUT, "  ... %04" PRIx32 " %s (%lu ms)\n",
             (uint32_t)status, sc_name_scanner_ready_status((uint32_t)status),
             (unsigned long)(io_monotonic_ms() - start_ms));
    }
    last = status;
    io_sleep_ms(HOLD_POLL_MS);
  }
  return 0;
}

int32_t sc_wait_start_line(io_scanner_handle scanner,
                           const sc_message_target* message) {
  bool seen_busy = false;
  uint32_t start_ms = io_monotonic_ms();
  int32_t last = -1;
  int32_t status;
  for(;;) {
    status = sc_poll_scanner_ready(scanner);
    if(status < 0) break;
    if(status != last) {
      sc_say(message, SC_MESSAGE_OUT, "  ... %04" PRIx32 " %s (%lu ms)\n",
             (uint32_t)status, sc_name_scanner_ready_status((uint32_t)status),
             (unsigned long)(io_monotonic_ms() - start_ms));
    }
    last = status;
    if(status == STATUS_DATA_READY || (status == 0x0000 && seen_busy)) break;
    if(status != 0x0000) seen_busy = true;
    if(seen_busy == false &&
       io_monotonic_ms() - start_ms >=
         IDLE_WITHOUT_A_MOVE_MEANS_IT_ENDED_BEFORE_THE_FIRST_LOOK_MS) {
      sc_say(message, SC_MESSAGE_OUT,
             "  idle from the first look: the carriage reached the start "
             "line while the last calibration line was handed on\n");
      break;
    }
    if(io_monotonic_ms() - start_ms > START_LINE_TIMEOUT_MS) {
      status = SC_START_LINE_TIMED_OUT;
      break;
    }
    io_sleep_ms(START_LINE_POLL_MS);
  }
  return status;
}
