/* SPDX-License-Identifier: GPL-2.0-or-later */
/* --probe L[:kinds][,L...] and --stall L:ms (scan, crop): verification
 * hooks in the image flood only (not calibration), run as Sancho's flood
 * hook (sc_stream.h sc_flood_hook). At kept line L the read queue is
 * drained, then: i = INQUIRY (live ring indices, state), g = GET WINDOW,
 * p = peek 4000:8ed0 (drum pos + target). Default kinds "i". A stall
 * stops reading for ms at line L (host-stall test). Every image flood
 * runs them all again. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_endian.h"
#include "io_scsi.h"
#include "maint.h"

/* --probe: at most this many probe lines */
#define MAX_PROBES 16

static struct {
  int64_t line;
  /* up to 3 kinds and the NUL */
  char kinds[4];
  /* already run in this flood */
  bool done;
} probes[MAX_PROBES];
static int32_t probe_count;
static int64_t stall_line = -1;
static uint32_t stall_ms;
/* the stall already ran in this flood */
static bool stalled;

int cli_parse_probes(const char* text) {
  const char* s = text;
  while(*s) {
    char* e;
    long l = strtol(s, &e, 10);
    size_t k = 0;
    if(e == s || l < 0 || probe_count == MAX_PROBES) return -1;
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

void cli_set_stall(int64_t line, uint32_t milliseconds) {
  stall_line = line;
  stall_ms = milliseconds;
}

/* One --probe at image line line, t ms into the flood: i = INQUIRY (live
 * ring indices, state), g = GET WINDOW, p = peek 4000:8ed0 (drum pos +
 * target). */
static void run_probe(int64_t line, const char* kinds, uint32_t t) {
  uint8_t cdb[10], buf[96];
  ft_err e;
  int r, i;
  printf("\nprobe line %ld (+%lu ms):\n", (long)line, (unsigned long)t);
  for(; *kinds; kinds++) {
    if(*kinds == 'i') {
      cli_cmd_inquiry();
    } else if(*kinds == 'g') {
      cli_cmd_getwin();
    } else if(*kinds == 'p' &&
              cli_build_memory_read(0x4000, 0x8ed0, 8, cdb, &e) >= 0) {
      memset(buf, 0, sizeof buf);
      r = cli_maint_peek(cdb, buf, 8);
      if(r < 0) {
        printf("peek 8ed0: %s\n", io_error_text(r));
        continue;
      }
      printf("peek 4000:8ed0:");
      for(i = 0; i < r; i++) printf(" %02x", buf[i]);
      printf("  drum pos %" PRIu32 " tgt %" PRIu32 "\n",
             ft_read_little_endian32(buf), ft_read_little_endian32(buf + 4));
    }
  }
  fflush(stdout);
}

int64_t cli_run_hooks(int64_t line, uint32_t elapsed_ms) {
  uint32_t called_ms = io_now_ms();
  /* line 0 is a new flood's first call */
  if(line == 0) {
    for(int32_t i = 0; i < probe_count; i++) probes[i].done = false;
    stalled = false;
  }
  for(int32_t i = 0; i < probe_count; i++) {
    if(probes[i].done == false && line >= probes[i].line) {
      probes[i].done = true;
      run_probe(line, probes[i].kinds, elapsed_ms + (io_now_ms() - called_ms));
    }
  }
  if(stalled == false && stall_line >= 0 && line >= stall_line) {
    stalled = true;
    printf("\nstall at line %" PRId64 ": no reads for %lu ms\n", line,
           (unsigned long)stall_ms);
    fflush(stdout);
    io_sleep_ms(stall_ms);
  }

  /* the next line one of them is due at, past line */
  int64_t next = -1;
  for(int32_t i = 0; i < probe_count; i++) {
    if(probes[i].done == false && (next < 0 || probes[i].line < next)) {
      next = probes[i].line;
    }
  }
  if(stalled == false && stall_line >= 0 && (next < 0 || stall_line < next)) {
    next = stall_line;
  }
  return next;
}
