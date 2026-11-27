/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_stream.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "../ftio/io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"

/* no full line for this long: the scan data ended */
#define NO_LINE_TIMEOUT_MS 5000

/* READ(10) of image data; the block length goes in bytes 7-8 */
static const uint8_t CDB_GRAB[10] = {0x28, 0, 0, 0, 0x28, 0, 0, 0, 0, 0};

/* ftio's words about a failing flood read (they start with a newline,
 * as the flood's own): ordinary output, as ft always printed them.
 * context is the sc_message_function* to tell. */
static void say_queue_failure(void* context, const char* text) {
  sc_message_function* message = *(sc_message_function**)context;
  sc_say(message, SC_MESSAGE_OUT, "%s", text);
}

int64_t sc_read_flood(int64_t total, uint16_t block_length,
                      const sc_flood* flood) {
  sc_message_function* message = flood->message;
  int64_t issued = 0, done = 0, kept = 0, shorts = 0, short_bytes = 0;
  bool failed = false, hook_due = false;
  /* the next kept line the hook wants to run at (-1: none) */
  int64_t hook_line = flood->hook != NULL ? 0 : -1;
  uint32_t start_ms = io_now_ms();

  uint8_t cdb[10];
  memcpy(cdb, CDB_GRAB, sizeof cdb);
  /* the 16-bit block length, high byte first */
  cdb[7] = (uint8_t)(block_length >> 8);
  cdb[8] = (uint8_t)(block_length & 0xff);
  io_read_queue* queue =
    io_read_queue_open(SC_FLOOD_DEPTH, cdb, block_length, SC_COMMAND_TIMEOUT_MS,
                       say_queue_failure, &message);
  if(queue == NULL) return 0;

  uint32_t last_full_ms = io_now_ms();
  while(kept < total) {
    if(*flood->abort && failed == false) {
      sc_say(message, SC_MESSAGE_OUT, "\ninterrupted\n");
      failed = true;
    }
    /* top up the queue: empty reads are normal, so the number of reads
     * is open-ended; stop issuing once the queue could fill total */
    if(failed == false) {
      hook_due = hook_line >= 0 && kept >= hook_line;
    }
    /* the hook runs on an empty queue: stop issuing until it has */
    if(hook_due && done == issued) {
      hook_line = flood->hook(kept, io_now_ms() - start_ms);
      hook_due = false;
      last_full_ms = io_now_ms();
    }
    while(failed == false &&
          hook_due == false &&
          kept + (issued - done) < total &&
          issued - done < SC_FLOOD_DEPTH) {
      /* safe: the sequence numbers stay far below 2^31 */
      if(io_read_queue_issue(queue, (int)(issued % SC_FLOOD_DEPTH),
                             (long)issued)) {
        failed = true;
        break;
      }
      issued++;
    }
    if(done == issued) {
      if(hook_due) continue;
      break;
    }
    if(io_now_ms() - last_full_ms > NO_LINE_TIMEOUT_MS) {
      sc_say(message, SC_MESSAGE_OUT,
             "\nno full block for 5 s; scan data ended?\n");
      failed = true;
    }

    /* reap the oldest */
    int slot = (int)(done % SC_FLOOD_DEPTH);
    uint8_t* line = io_read_queue_buffer(queue, slot);
    uint32_t got = 0;
    int read_result =
      io_read_queue_wait(queue, slot, (long)done, SC_COMMAND_TIMEOUT_MS, &got);
    if(read_result == IO_READ_TIMEOUT) {
      sc_say(message, SC_MESSAGE_OUT, "\nflood read %" PRId64 ": timed out\n",
             done);
      failed = true;
      break;
    }
    if(read_result == IO_READ_SHORT) {
      /* a short transfer, the host is ahead of the CCD: no line. Its
       * bytes are never kept: on Windows there are none, on Linux every
       * empty read brings 10 (ff ff ff ff ff ff 00 00 00 00), and any
       * kept would shift every later line of the file. Counted in the
       * summary only (one line per read would bury ftwebd's log). */
      shorts++;
      short_bytes += got;
    } else if(read_result != IO_READ_FULL) {
      /* io_read_queue_wait told message why */
      failed = true;
    } else if(failed == false) {
      if(flood->sink(flood->sink_context, line, (uint32_t)got) != 0) {
        failed = true;
      } else {
        kept++;
      }
      last_full_ms = io_now_ms();
    }
    done++;
    if(flood->report != NULL) {
      flood->report(flood->report_context, kept, total, failed,
                    got == block_length);
    }
  }
  io_read_queue_close(queue, failed);
  uint32_t elapsed_ms = io_now_ms() - start_ms;
  sc_say(message, SC_MESSAGE_OUT,
         "  [flood: %" PRId64 " reads in %lu ms; %" PRId64 " full, %" PRId64
         " short (%" PRId64 " bytes)]\n",
         done, (unsigned long)elapsed_ms, kept, shorts, short_bytes);
  return kept;
}
