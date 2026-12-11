/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_bus_diary.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define EMA_WEIGHT_OF_THE_NEW_INTERVAL 4

_Static_assert(SC_PICO_SCSI_BAD_REQUEST + 1 == SC_PICO_DIARY_OUTCOMES,
               "one count per sc_pico_scsi_outcome");

static const char* const OUTCOME_NAMES[SC_PICO_DIARY_OUTCOMES] = {
  "ok", "no select", "timeout", "parity", "overrun", "phase", "bad request"};

typedef struct line_name {
  uint32_t line;
  const char* name;
} line_name;

static const line_name TARGET_LINE_NAMES[] = {
  {SC_PICO_SCSI_LINE_BSY, "BSY"}, {SC_PICO_SCSI_LINE_CD, "C/D"},
  {SC_PICO_SCSI_LINE_IO, "I/O"},  {SC_PICO_SCSI_LINE_MSG, "MSG"},
  {SC_PICO_SCSI_LINE_REQ, "REQ"}, {SC_PICO_SCSI_LINE_PARITY, "DBP"}};

static const char* const PHASE_NAMES[] = {
  "data-out",     "data-in",     "command",     "status",
  "reserved-out", "reserved-in", "message-out", "message-in"};

#define TARGET_LINE_NAME_COUNT \
  (sizeof TARGET_LINE_NAMES / sizeof TARGET_LINE_NAMES[0])

void sc_pico_pace_note_reply(sc_pico_pace* pace, bool is_full,
                             uint32_t now_ms) {
  pace->was_short = is_full == false;
  if(is_full == false) return;
  if(pace->has_full) {
    int64_t interval_ms = (int64_t)(uint32_t)(now_ms - pace->last_full_ms);
    int64_t average_ms = pace->full_interval_ms;
    if(average_ms == 0)
      average_ms = interval_ms;
    else
      average_ms += (interval_ms - average_ms) / EMA_WEIGHT_OF_THE_NEW_INTERVAL;
    pace->full_interval_ms = (uint32_t)average_ms;
  }
  pace->has_full = true;
  pace->last_full_ms = now_ms;
}

uint32_t sc_pico_pace_wait_ms_before_the_next_read(const sc_pico_pace* pace) {
  if(pace->was_short == false) return 0;
  uint32_t wait_ms =
    pace->full_interval_ms / SC_PICO_PACE_SHARE_OF_THE_LINE_INTERVAL;
  if(wait_ms < SC_PICO_PACE_SHORTEST_WAIT_MS)
    return SC_PICO_PACE_SHORTEST_WAIT_MS;
  if(wait_ms > SC_PICO_PACE_LONGEST_WAIT_MS)
    return SC_PICO_PACE_LONGEST_WAIT_MS;
  return wait_ms;
}

bool sc_pico_diary_note_is_worth_keeping(sc_pico_diary* diary,
                                         const sc_pico_diary_entry* entry,
                                         bool is_bus_still_busy) {
  diary->entries[diary->entries_written % SC_PICO_DIARY_COMMANDS] = *entry;
  diary->entries_written++;
  if(entry->outcome < SC_PICO_DIARY_OUTCOMES)
    diary->outcome_counts[entry->outcome]++;
  if(entry->outcome == SC_PICO_SCSI_OK) {
    diary->is_wedge_kept_since_a_good_command = false;
    return entry->drain.check != SC_PICO_SCSI_BUS_WAS_FREE;
  }
  bool is_wedge = entry->outcome == SC_PICO_SCSI_TIMEOUT && is_bus_still_busy;
  if(is_wedge == false || diary->is_wedge_kept_since_a_good_command)
    return false;
  diary->is_wedge_kept_since_a_good_command = true;
  return true;
}

typedef struct text {
  char* out;
  size_t capacity;
  size_t length;
} text;

static void append(text* to, const char* format, ...) {
  if(to->length >= to->capacity) return;
  va_list arguments;
  va_start(arguments, format);
  int wrote = vsnprintf(to->out + to->length, to->capacity - to->length, format,
                        arguments);
  va_end(arguments);
  if(wrote < 0) return;
  to->length += (size_t)wrote;
  if(to->length >= to->capacity) to->length = to->capacity - 1;
}

static void append_counts(text* to, const sc_pico_diary* diary) {
  for(uint32_t outcome = 0; outcome < SC_PICO_DIARY_OUTCOMES; outcome++) {
    append(to, "%s%s %lu", outcome == 0 ? "" : ", ", OUTCOME_NAMES[outcome],
           (unsigned long)diary->outcome_counts[outcome]);
  }
}

static void append_lines(text* to, uint32_t lines) {
  bool has_any = false;
  for(size_t index = 0; index < TARGET_LINE_NAME_COUNT; index++) {
    if((lines & TARGET_LINE_NAMES[index].line) == 0) continue;
    append(to, "%s%s", has_any ? " " : "", TARGET_LINE_NAMES[index].name);
    has_any = true;
  }
  append(to, "%sdata %02x", has_any ? " " : "",
         (unsigned)(lines & SC_PICO_SCSI_LINE_DATA));
}

static void append_drain(text* to, const sc_pico_scsi_drain* drain) {
  uint32_t lines = drain->asserted_lines_at_the_end;
  if(drain->check == SC_PICO_SCSI_BUS_WAS_FREE) {
    append(to, "bus free");
    return;
  }
  append(to, "%s an orphaned transfer: %lu bytes, status %02x, phases",
         drain->check == SC_PICO_SCSI_BUS_DRAINED ? "drained" : "draining",
         (unsigned long)drain->bytes, (unsigned)drain->status);
  for(uint32_t phase = 0; phase < 8; phase++)
    if((drain->phases_seen & (1u << phase)) != 0)
      append(to, " %s", PHASE_NAMES[phase]);
  append(to, ", first bytes");
  for(uint32_t at = 0; at < drain->bytes && at < SC_PICO_SCSI_DRAIN_KEPT_BYTES;
      at++)
    append(to, " %02x", (unsigned)drain->first_bytes[at]);
  if(drain->check == SC_PICO_SCSI_BUS_DRAINED) return;
  if(drain->check == SC_PICO_SCSI_BUS_WAITS_FOR_DATA_FROM_US)
    append(to,
           "; the scanner is stuck waiting for data, sent none: "
           "power-cycle it");
  append(to, "; the bus stays busy, lines ");
  append_lines(to, lines);
}

static void append_entry(text* to, const sc_pico_diary_entry* entry) {
  if(entry->drain.check != SC_PICO_SCSI_BUS_WAS_FREE) {
    append(to, "%lu ms ", (unsigned long)entry->at_ms);
    append_drain(to, &entry->drain);
    append(to, "\n");
  }
  append(to, "%lu ms cdb", (unsigned long)entry->at_ms);
  for(uint32_t index = 0; index < SC_PICO_DIARY_CDB_BYTES; index++)
    append(to, " %02x", (unsigned)entry->cdb[index]);
  append(to, ": %s status %02x, %lu of %lu bytes, %lu us, lines ",
         entry->outcome < SC_PICO_DIARY_OUTCOMES ? OUTCOME_NAMES[entry->outcome]
                                                 : "unknown",
         (unsigned)entry->status, (unsigned long)entry->moved_bytes,
         (unsigned long)entry->asked_bytes, (unsigned long)entry->elapsed_us);
  append_lines(to, entry->asserted_lines_at_the_end);
  append(to, "\n");
}

size_t sc_pico_diary_write_counts(const sc_pico_diary* diary, char* out,
                                  size_t capacity) {
  if(capacity == 0) return 0;
  text to = {out, capacity, 0};
  out[0] = '\0';
  append_counts(&to, diary);
  return to.length;
}

size_t sc_pico_diary_write_wedge_text(const sc_pico_diary* diary, char* out,
                                      size_t capacity) {
  if(capacity == 0) return 0;
  text to = {out, capacity, 0};
  out[0] = '\0';
  uint32_t kept = diary->entries_written < SC_PICO_DIARY_COMMANDS
                    ? diary->entries_written
                    : SC_PICO_DIARY_COMMANDS;
  append(&to, "commands since start: ");
  append_counts(&to, diary);
  append(&to, "\nlast %lu commands, oldest first:\n", (unsigned long)kept);
  for(uint32_t index = diary->entries_written - kept;
      index != diary->entries_written; index++) {
    append_entry(&to, &diary->entries[index % SC_PICO_DIARY_COMMANDS]);
  }
  return to.length;
}

size_t sc_pico_diary_write_drain_text(const sc_pico_scsi_drain* drain,
                                      char* out, size_t capacity) {
  if(capacity == 0) return 0;
  text to = {out, capacity, 0};
  out[0] = '\0';
  append_drain(&to, drain);
  return to.length;
}
