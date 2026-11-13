/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_scan.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "../ftio/io_scsi.h"
#include "ft_endian.h"
#include "ft_preview.h"
#include "sc_commands.h"
#include "sc_internal.h"

#define HOLD_POLL_MS 265
#define START_LINE_POLL_MS 150
#define START_LINE_TIMEOUT_MS 90000
/* ScannerReady: the flood may start */
#define STATUS_DATA_READY 0x1060

void sc_apply_scan_overrides(const uint8_t* scan, int64_t ccd, int64_t lens,
                             int32_t lamp, uint8_t* scan_out,
                             uint8_t* end_out) {
  memcpy(scan_out, scan, SC_WINDOW_LENGTH);
  if(ccd >= 0) {
    ft_write_big_endian32(scan_out, FT_DESCRIPTOR_CCD_OFFSET, ccd);
    ft_write_big_endian32(scan_out, FT_DESCRIPTOR_LENS_OFFSET, lens);
  }
  /* safe: lamp is 0..255 here */
  if(lamp >= 0) scan_out[SC_LAMP_OFFSET] = (uint8_t)lamp;
  memcpy(end_out, scan_out, SC_WINDOW_LENGTH);
  memset(end_out + SC_END_ZERO_FIRST, 0, SC_END_ZERO_END - SC_END_ZERO_FIRST);
}

int32_t sc_hold(uint32_t start_ms, uint32_t hold_ms,
                sc_message_function* message) {
  int32_t last = -1;
  while(io_now_ms() - start_ms < hold_ms) {
    int32_t status = sc_poll_once();
    if(status < 0) {
      sc_say(message, SC_MESSAGE_OUT, "poll: %s\n", io_error_text(status));
      return -1;
    }
    if(status != last) {
      sc_say(message, SC_MESSAGE_OUT, "  ... %04" PRIx32 " %s (%lu ms)\n",
             (uint32_t)status, sc_poll_name((uint32_t)status),
             (unsigned long)(io_now_ms() - start_ms));
    }
    last = status;
    io_sleep_ms(HOLD_POLL_MS);
  }
  return 0;
}

int32_t sc_wait_start_line(sc_message_function* message) {
  bool seen_busy = false;
  uint32_t start_ms = io_now_ms();
  int32_t last = -1;
  int32_t status;
  for(;;) {
    status = sc_poll_once();
    if(status < 0) break;
    if(status != last) {
      sc_say(message, SC_MESSAGE_OUT, "  ... %04" PRIx32 " %s (%lu ms)\n",
             (uint32_t)status, sc_poll_name((uint32_t)status),
             (unsigned long)(io_now_ms() - start_ms));
    }
    last = status;
    if(status == STATUS_DATA_READY || (status == 0x0000 && seen_busy)) break;
    if(status != 0x0000) seen_busy = true;
    if(io_now_ms() - start_ms > START_LINE_TIMEOUT_MS) {
      status = SC_START_LINE_TIMED_OUT;
      break;
    }
    io_sleep_ms(START_LINE_POLL_MS);
  }
  return status;
}
