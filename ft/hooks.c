/* SPDX-License-Identifier: GPL-2.0-or-later */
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

#define MAX_PROBES 16
#define MAX_KINDS 3
#define PROBE_INQUIRY 'i'
#define PROBE_GET_WINDOW 'g'
#define PROBE_PEEK_DRUM_POSITION_AND_TARGET 'p'
#define DRUM_POSITION_AND_TARGET_OFFSET 0x8ed0
#define DRUM_POSITION_AND_TARGET_BYTES 8

static struct {
  int64_t line;
  char kinds[MAX_KINDS + 1];
  bool ran_in_this_flood;
} probes[MAX_PROBES];
static int32_t probe_count;
static int64_t stall_line = -1;
static uint32_t stall_ms;
static bool stalled_in_this_flood;

int cli_parse_probes(const char* text) {
  const char* s = text;
  while(*s) {
    char* e;
    long l = strtol(s, &e, 10);
    size_t k = 0;
    if(e == s || l < 0 || probe_count == MAX_PROBES) return -1;
    probes[probe_count].line = l;
    if(*e == ':') {
      for(e++; *e && *e != ',' && k < MAX_KINDS; e++) {
        if(strchr("igp", *e) == NULL) return -1;
        probes[probe_count].kinds[k++] = *e;
      }
    }
    if(k == 0) probes[probe_count].kinds[k++] = PROBE_INQUIRY;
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

void cli_set_stall(int64_t image_line_or_negative, uint32_t milliseconds) {
  stall_line = image_line_or_negative;
  stall_ms = milliseconds;
}

static void run_probe(int64_t line, const char* kinds,
                      uint32_t elapsed_in_flood_ms) {
  uint8_t cdb[10], buf[96];
  ft_err e;
  int r, i;
  printf("\nprobe line %ld (+%lu ms):\n", (long)line,
         (unsigned long)elapsed_in_flood_ms);
  for(; *kinds; kinds++) {
    if(*kinds == PROBE_INQUIRY) {
      cli_cmd_inquiry();
    } else if(*kinds == PROBE_GET_WINDOW) {
      cli_cmd_getwin();
    } else if(*kinds == PROBE_PEEK_DRUM_POSITION_AND_TARGET &&
              cli_build_memory_read(
                MAINT_SEGMENT_DATA, DRUM_POSITION_AND_TARGET_OFFSET,
                DRUM_POSITION_AND_TARGET_BYTES, cdb, &e) >= 0) {
      memset(buf, 0, sizeof buf);
      r = cli_maint_peek(cdb, buf, DRUM_POSITION_AND_TARGET_BYTES);
      if(r < 0) {
        printf("peek 8ed0: %s\n", io_describe_last_failure(r));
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
  uint32_t called_ms = io_monotonic_ms();
  bool is_new_flood = line == 0;
  if(is_new_flood) {
    for(int32_t i = 0; i < probe_count; i++)
      probes[i].ran_in_this_flood = false;
    stalled_in_this_flood = false;
  }
  for(int32_t i = 0; i < probe_count; i++) {
    if(probes[i].ran_in_this_flood == false && line >= probes[i].line) {
      probes[i].ran_in_this_flood = true;
      run_probe(line, probes[i].kinds,
                elapsed_ms + (io_monotonic_ms() - called_ms));
    }
  }
  if(stalled_in_this_flood == false && stall_line >= 0 && line >= stall_line) {
    stalled_in_this_flood = true;
    printf("\nstall at line %" PRId64 ": no reads for %lu ms\n", line,
           (unsigned long)stall_ms);
    fflush(stdout);
    io_sleep_ms(stall_ms);
  }

  int64_t next_due_line = -1;
  for(int32_t i = 0; i < probe_count; i++) {
    if(probes[i].ran_in_this_flood == false &&
       (next_due_line < 0 || probes[i].line < next_due_line)) {
      next_due_line = probes[i].line;
    }
  }
  if(stalled_in_this_flood == false &&
     stall_line >= 0 &&
     (next_due_line < 0 || stall_line < next_due_line)) {
    next_due_line = stall_line;
  }
  return next_due_line;
}
