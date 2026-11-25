/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_stream.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../ftio/io_scsi.h"
#include "sc_commands.h"
#include "sc_internal.h"

/* no full line for this long: the scan data ended */
#define NO_LINE_TIMEOUT_MS 5000

/* --probe and --stall (scan, crop): verification hooks in the image flood
 * only (not calibration). At kept line L the read queue is drained, then
 * the probe runs (sc_probe_function). A stall stops reading for ms at
 * line L (host-stall test). */
static struct {
  int64_t line;
  /* up to 3 kinds and the NUL */
  char kinds[4];
} probes[SC_MAX_PROBES];
static int32_t probe_count;
static int64_t stall_line = -1;
static uint32_t stall_ms;

int32_t sc_parse_probes(const char* text) {
  const char* s = text;
  while(*s) {
    char* e;
    long l = strtol(s, &e, 10);
    size_t k = 0;
    if(e == s || l < 0 || probe_count == SC_MAX_PROBES) return -1;
    probes[probe_count].line = l;
    if(*e == ':') {
      for(e++; *e && *e != ',' && k < 3; e++) {
        if(strchr("igp", *e) == NULL) return -1;
        probes[probe_count].kinds[k++] = *e;
      }
    }
    if(k == 0) probes[probe_count].kinds[k++] = 'i';
    probes[probe_count].kinds[k] = 0;
    probe_count++;
    if(*e == ',') {
      e++;
    } else if(*e) {
      return -1;
    }
    s = e;
  }
  return 0;
}

/* ftio's words about a failing flood read (they start with a newline,
 * as the flood's own): ordinary output, as ft always printed them.
 * context is the sc_message_function* to tell. */
static void say_queue_failure(void* context, const char* text) {
  sc_message_function* message = *(sc_message_function**)context;
  sc_say(message, SC_MESSAGE_OUT, "%s", text);
}

void sc_set_stall(int64_t line, uint32_t milliseconds) {
  stall_line = line;
  stall_ms = milliseconds;
}

int64_t sc_read_flood(int64_t total, uint16_t block_length,
                      const sc_flood* flood) {
  sc_message_function* message = flood->message;
  int64_t issued = 0, done = 0, kept = 0, shorts = 0, short_bytes = 0;
  bool failed = false, hook_due = false, stalled = false;
  bool probed[SC_MAX_PROBES] = {false};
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
    if(flood->hooks_on && failed == false) {
      hook_due = stalled == false && stall_line >= 0 && kept >= stall_line;
      for(int32_t i = 0; i < probe_count; i++) {
        if(probed[i] == false && kept >= probes[i].line) hook_due = true;
      }
    }
    /* a hook runs on an empty queue: stop issuing until it has */
    if(hook_due && done == issued) {
      for(int32_t i = 0; i < probe_count; i++) {
        if(probed[i] == false && kept >= probes[i].line) {
          probed[i] = true;
          if(flood->probe != NULL) {
            flood->probe(kept, probes[i].kinds, io_now_ms() - start_ms);
          }
        }
      }
      if(stalled == false && stall_line >= 0 && kept >= stall_line) {
        stalled = true;
        sc_say(message, SC_MESSAGE_OUT,
               "\nstall at line %" PRId64 ": no reads for %lu ms\n", kept,
               (unsigned long)stall_ms);
        io_sleep_ms(stall_ms);
      }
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
    uint32_t timeout_ms = kept == 0 && flood->first_line_timeout_ms > 0
                            ? flood->first_line_timeout_ms
                            : NO_LINE_TIMEOUT_MS;
    if(io_now_ms() - last_full_ms > timeout_ms) {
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
