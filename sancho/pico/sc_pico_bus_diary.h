/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_BUS_DIARY_H
#define SC_PICO_BUS_DIARY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_pico_scsi.h"

#define SC_PICO_DIARY_COMMANDS 8
#define SC_PICO_DIARY_CDB_BYTES 10
#define SC_PICO_DIARY_OUTCOMES 7
#define SC_PICO_PACE_SHARE_OF_THE_LINE_INTERVAL 4u
#define SC_PICO_PACE_SHORTEST_WAIT_MS 1u
#define SC_PICO_PACE_LONGEST_WAIT_MS 25u

typedef struct sc_pico_pace {
  uint32_t last_full_ms;
  uint32_t full_interval_ms;
  bool has_full;
  bool was_short;
} sc_pico_pace;

void sc_pico_pace_note_reply(sc_pico_pace* pace, bool is_full, uint32_t now_ms);

uint32_t sc_pico_pace_wait_ms_before_the_next_read(const sc_pico_pace* pace);

typedef struct sc_pico_diary_entry {
  uint32_t at_ms;
  uint8_t cdb[SC_PICO_DIARY_CDB_BYTES];
  uint8_t outcome;
  uint8_t status;
  uint32_t asked_bytes;
  uint32_t moved_bytes;
  uint32_t elapsed_us;
  uint32_t asserted_lines_at_the_end;
  sc_pico_scsi_drain drain;
} sc_pico_diary_entry;

typedef struct sc_pico_diary {
  sc_pico_diary_entry entries[SC_PICO_DIARY_COMMANDS];
  uint32_t entries_written;
  uint32_t outcome_counts[SC_PICO_DIARY_OUTCOMES];
  bool is_wedge_kept_since_a_good_command;
} sc_pico_diary;

bool sc_pico_diary_note_is_worth_keeping(sc_pico_diary* diary,
                                         const sc_pico_diary_entry* entry,
                                         bool is_bus_still_busy);

size_t sc_pico_diary_write_drain_text(const sc_pico_scsi_drain* drain,
                                      char* out, size_t capacity);

size_t sc_pico_diary_write_counts(const sc_pico_diary* diary, char* out,
                                  size_t capacity);

size_t sc_pico_diary_write_wedge_text(const sc_pico_diary* diary, char* out,
                                      size_t capacity);

#endif
