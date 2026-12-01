/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_stream.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"

#define NO_FULL_LINE_TIMEOUT_MS 5000

static const uint8_t CDB_READ10_IMAGE[10] = {0x28, 0, 0, 0, 0x28,
                                             0,    0, 0, 0, 0};
#define READ10_BLOCK_LENGTH_OFFSET 7

static void say_queue_failure(void* message_pointer, const char* text) {
  const sc_message_target* message =
    *(const sc_message_target**)message_pointer;
  sc_say(message, SC_MESSAGE_OUT, "%s", text);
}

static int ring_slot_of(int64_t read_index) {
  return (int)(read_index % SC_FLOOD_DEPTH);
}

static long sequence_number_of(int64_t read_index_far_below_2_to_31) {
  return (long)read_index_far_below_2_to_31;
}

int64_t sc_read_flood(io_scanner_handle scanner, int64_t total_lines,
                      uint16_t line_bytes, const sc_flood* flood) {
  const sc_message_target* message = flood->message;
  int64_t issued = 0, done = 0, kept = 0, shorts = 0, short_bytes = 0;
  bool failed = false, hook_due = false;
  int64_t next_hook_line = flood->hook != NULL ? 0 : SC_FLOOD_NO_HOOK_LINE;
  uint32_t start_ms = io_monotonic_ms();

  uint8_t cdb[10];
  memcpy(cdb, CDB_READ10_IMAGE, sizeof cdb);
  ft_write_big_endian16(cdb, READ10_BLOCK_LENGTH_OFFSET, line_bytes);
  io_read_queue* queue =
    io_read_queue_open(scanner, SC_FLOOD_DEPTH, cdb, line_bytes,
                       SC_COMMAND_TIMEOUT_MS, say_queue_failure, &message);
  if(queue == NULL) return 0;

  uint32_t last_full_ms = io_monotonic_ms();
  while(kept < total_lines) {
    if(sc_atomic_flag_is_set(flood->abort) && failed == false) {
      sc_say(message, SC_MESSAGE_OUT, "\ninterrupted\n");
      failed = true;
    }
    if(failed == false) {
      hook_due = next_hook_line >= 0 && kept >= next_hook_line;
    }
    if(hook_due && done == issued) {
      next_hook_line = flood->hook(kept, io_monotonic_ms() - start_ms);
      hook_due = false;
      last_full_ms = io_monotonic_ms();
    }
    while(failed == false &&
          hook_due == false &&
          kept + (issued - done) < total_lines &&
          issued - done < SC_FLOOD_DEPTH) {
      if(io_read_queue_issue(queue, ring_slot_of(issued),
                             sequence_number_of(issued))) {
        failed = true;
        break;
      }
      issued++;
    }
    if(done == issued) {
      if(hook_due) continue;
      break;
    }
    if(io_monotonic_ms() - last_full_ms > NO_FULL_LINE_TIMEOUT_MS) {
      sc_say(message, SC_MESSAGE_OUT,
             "\nno full block for 5 s; scan data ended?\n");
      failed = true;
    }

    int slot = ring_slot_of(done);
    uint8_t* line = io_read_queue_buffer(queue, slot);
    uint32_t got = 0;
    int read_result = io_read_queue_wait(queue, slot, sequence_number_of(done),
                                         SC_COMMAND_TIMEOUT_MS, &got);
    if(read_result == IO_READ_TIMEOUT) {
      sc_say(message, SC_MESSAGE_OUT, "\nflood read %" PRId64 ": timed out\n",
             done);
      failed = true;
      break;
    }
    if(read_result == IO_READ_UNDERRUN) {
      shorts++;
      short_bytes += got;
    } else if(read_result != IO_READ_FULL) {
      failed = true;
    } else if(failed == false) {
      if(flood->sink(flood->sink_context, line, (uint32_t)got) != 0) {
        failed = true;
      } else {
        kept++;
      }
      last_full_ms = io_monotonic_ms();
    }
    done++;
    if(flood->report != NULL) {
      flood->report(flood->report_context, kept, total_lines, failed,
                    got == line_bytes);
    }
  }
  io_read_queue_close(queue, failed);
  uint32_t elapsed_ms = io_monotonic_ms() - start_ms;
  sc_say(message, SC_MESSAGE_OUT,
         "  [flood: %" PRId64 " reads in %lu ms; %" PRId64 " full, %" PRId64
         " short (%" PRId64 " bytes)]\n",
         done, (unsigned long)elapsed_ms, kept, shorts, short_bytes);
  return kept;
}
