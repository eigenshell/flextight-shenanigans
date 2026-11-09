/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_maint.h"

#include <inttypes.h>
#include <stdint.h>
#include <string.h>

#include "../ftio/ftio.h"
#include "../libft/ft_maint.h"
#include "sc_commands.h"
#include "sc_internal.h"

#define IDLE_TIMEOUT_MS 10000
#define IDLE_POLL_MS 200
/* report progress every 16 KiB */
#define PROGRESS_EVERY 0x4000

int32_t sc_maint_wait_idle(sc_message_function* message) {
  uint32_t start_ms = now_ms();
  for(;;) {
    int32_t status = sc_poll_once();
    sc_say(message, SC_MESSAGE_OUT, "  poll %04" PRIx32 " %s\n",
           status < 0 ? 0 : (uint32_t)status,
           status < 0 ? "poll failed" : sc_poll_name((uint32_t)status));
    if(status == 0x0000) return 0;
    if(now_ms() - start_ms > IDLE_TIMEOUT_MS) {
      sc_say(message, SC_MESSAGE_OUT,
             "not idle after 10 s: STOP, power-cycle and re-upload "
             "(README: Maintenance writes)\n");
      return -1;
    }
    sleep_ms(IDLE_POLL_MS);
  }
}

int32_t sc_maint_check_idle(sc_message_function* message) {
  int32_t status = sc_poll_once();
  if(status != 0x0000) {
    sc_say(message, SC_MESSAGE_ERROR,
           "maint: scanner not idle (%04" PRIx32 " %s); refusing\n",
           status < 0 ? 0 : (uint32_t)status,
           status < 0 ? "poll failed" : sc_poll_name((uint32_t)status));
    return -1;
  }
  return 0;
}

int32_t sc_maint_read_flash(uint8_t* image, sc_message_function* message) {
  static const struct {
    uint32_t segment;
    uint32_t length;
  } parts[] = {
    {0xe000, 0x10000},
    {0xf000, 0x10000},
    {0xc000, FT_MAINT_LOADER_BYTES},
  };
  uint32_t at = 0;

  if(sc_maint_check_idle(message) != 0) return -1;
  for(size_t p = 0; p < sizeof parts / sizeof parts[0]; p++) {
    uint32_t segment = parts[p].segment;
    for(uint32_t offset = 0; offset < parts[p].length;
        offset += FT_MAINT_MAX_PEEK_BYTES) {
      uint8_t command[10];
      ft_err error;
      if(ft_build_memory_read(segment, offset, FT_MAINT_MAX_PEEK_BYTES, command,
                              &error) < 0) {
        sc_say(message, SC_MESSAGE_ERROR, "%s\n", error.message);
        return -1;
      }
      int32_t response =
        scsi_send_command(command, 10, SCSI_FROM_DEVICE, image + at,
                          FT_MAINT_MAX_PEEK_BYTES, SC_COMMAND_TIMEOUT_MS);
      if(response != FT_MAINT_MAX_PEEK_BYTES) {
        sc_say(message, SC_MESSAGE_OUT,
               "%04" PRIx32 ":%04" PRIx32
               ": %s; dump incomplete, nothing written\n",
               segment, offset,
               response < 0 ? scsi_error_text(response) : "short read");
        sc_maint_wait_idle(message);
        return -1;
      }
      at += FT_MAINT_MAX_PEEK_BYTES;
      if(offset % PROGRESS_EVERY == PROGRESS_EVERY - FT_MAINT_MAX_PEEK_BYTES) {
        sc_say(message, SC_MESSAGE_OUT, "  %04" PRIx32 ":%04" PRIx32 " done\n",
               segment, offset);
      }
    }
  }
  /* safe: at is SC_FLASH_DUMP_BYTES, far below 2^31 */
  return (int32_t)at;
}

int32_t sc_maint_peek(const uint8_t command[10], uint8_t* buffer,
                      uint32_t length) {
  memset(buffer, 0, length);
  return scsi_send_command(command, 10, SCSI_FROM_DEVICE, buffer, length,
                           SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_maint_send(const uint8_t command[10], uint8_t* packet,
                      uint32_t length) {
  return scsi_send_command(command, 10, SCSI_TO_DEVICE, packet, length,
                           SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_maint_await_write(sc_message_function* message) {
  sleep_ms(SC_MAINT_SETTLE_MS);
  return sc_maint_wait_idle(message);
}
