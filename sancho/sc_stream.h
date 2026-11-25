/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_STREAM_H
#define SC_STREAM_H

#include <stdbool.h>
#include <stdint.h>

#include "sancho.h"

/* The line flood: keep SC_FLOOD_DEPTH ReadExt requests queued (io_scsi.h
 * io_read_queue: overlapped on Windows, sg's async interface on Linux) so
 * the port driver issues them back-to-back (FlexColor reaches ~1700
 * reads/s; one-at-a-time reads top out at ~460/s). Most reads come back
 * EMPTY (an underrun: 0 bytes, SRB 0x12 on Windows; 10 marker bytes on
 * Linux): the CCD delivers ~130 lines/s and the flood is really a polling
 * loop. Reads continue until the wanted number of full lines is kept. */

#define SC_FLOOD_DEPTH 8
/* --probe: at most this many probe lines */
#define SC_MAX_PROBES 16

/* Takes one full line (length bytes): 0 kept, anything else an error that
 * ends the flood. */
typedef int32_t sc_line_sink(void* context, const uint8_t* line,
                             uint32_t length);

/* Told after every read that came back: kept full lines so far, of total;
 * failed once the flood has failed; is_full_line when this read was a
 * whole line. context is the flood's report_context. */
typedef void sc_flood_report(void* context, int64_t kept, int64_t total,
                             bool failed, bool is_full_line);

/* Runs one --probe at kept line line, elapsed_ms into the flood; kinds is
 * a string of i (INQUIRY), g (GET WINDOW), p (peek). The read queue is
 * empty while it runs. */
typedef void sc_probe_function(int64_t line, const char* kinds,
                               uint32_t elapsed_ms);

/* How one flood runs. */
typedef struct sc_flood {
  /* where the full lines go, with its context */
  sc_line_sink* sink;
  void* sink_context;
  /* NULL: no per-read report */
  sc_flood_report* report;
  /* handed to report */
  void* report_context;
  /* runs the --probe hooks; NULL: none */
  sc_probe_function* probe;
  /* the --probe / --stall hooks apply (the image flood only) */
  bool hooks_on;
  /* set (Ctrl+C): stop reading, the flood fails */
  volatile int* abort;
  /* what the flood says (interrupts, stalls, its summary); NULL: silent */
  sc_message_function* message;
  /* the longest wait for the first full line (ms); 0: as for every
   * other (a scan with no calibration streams from the moment its
   * descriptor went: its first line comes after the carriage's seek) */
  uint32_t first_line_timeout_ms;
} sc_flood;

/* Floods ReadExt of block_length-byte lines until total full lines went
 * to flood->sink, in order. Returns the lines kept (less than total when
 * it failed); 0 when the read queue did not open. */
int64_t sc_read_flood(int64_t total, uint16_t block_length,
                      const sc_flood* flood);

/* --probe L[:igp][,L...]: adds the probe lines (kinds default "i").
 * 0, or -1 on bad text or more than SC_MAX_PROBES. */
int32_t sc_parse_probes(const char* text);

/* --stall L:ms: stop reading for stall_ms at image line line (-1: none). */
void sc_set_stall(int64_t line, uint32_t stall_ms);

#endif
