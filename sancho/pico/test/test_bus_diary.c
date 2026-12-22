/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_pico_bus_diary.h"
#include "sc_pico_platform.h"
#include "sc_pico_runtime.h"
#include "sc_pico_scsi.h"
#include "test/ftest.h"

static const uint8_t READ10_OF_7200_BYTES[10] = {0x28, 0, 0,    0,    0x28,
                                                 0,    0, 0x1c, 0x20, 0};

static void test_no_wait_before_the_first_read_or_after_a_full_line(void) {
  sc_pico_pace pace;
  memset(&pace, 0, sizeof pace);
  CHECK(sc_pico_pace_wait_ms_before_the_next_read(&pace) == 0);
  sc_pico_pace_note_reply(&pace, true, 100);
  CHECK(sc_pico_pace_wait_ms_before_the_next_read(&pace) == 0);
}

static void test_a_short_reply_before_any_full_line_waits_1_ms(void) {
  sc_pico_pace pace;
  memset(&pace, 0, sizeof pace);
  sc_pico_pace_note_reply(&pace, false, 5);
  CHECK(sc_pico_pace_wait_ms_before_the_next_read(&pace) == 1);
}

static void test_a_short_reply_waits_a_quarter_of_the_line_interval(void) {
  sc_pico_pace pace;
  memset(&pace, 0, sizeof pace);
  sc_pico_pace_note_reply(&pace, true, 1000);
  sc_pico_pace_note_reply(&pace, true, 1008);
  sc_pico_pace_note_reply(&pace, false, 1009);
  CHECK(sc_pico_pace_wait_ms_before_the_next_read(&pace) == 2);
}

static void test_slow_lines_wait_at_most_25_ms(void) {
  sc_pico_pace pace;
  memset(&pace, 0, sizeof pace);
  sc_pico_pace_note_reply(&pace, true, 0);
  sc_pico_pace_note_reply(&pace, true, 100);
  sc_pico_pace_note_reply(&pace, false, 101);
  CHECK(sc_pico_pace_wait_ms_before_the_next_read(&pace) == 25);
}

static void test_the_interval_follows_a_quarter_of_each_change(void) {
  sc_pico_pace pace;
  memset(&pace, 0, sizeof pace);
  sc_pico_pace_note_reply(&pace, true, 0);
  sc_pico_pace_note_reply(&pace, true, 40);
  sc_pico_pace_note_reply(&pace, true, 40);
  CHECK(pace.full_interval_ms == 30);
}

static void test_the_interval_survives_the_clock_wrap(void) {
  sc_pico_pace pace;
  memset(&pace, 0, sizeof pace);
  sc_pico_pace_note_reply(&pace, true, UINT32_MAX - 1);
  sc_pico_pace_note_reply(&pace, true, 28);
  CHECK(pace.full_interval_ms == 30);
}

static sc_pico_diary_entry entry_of(uint32_t at_ms, uint8_t outcome,
                                    uint32_t lines) {
  sc_pico_diary_entry entry;
  memset(&entry, 0, sizeof entry);
  entry.at_ms = at_ms;
  memcpy(entry.cdb, READ10_OF_7200_BYTES, sizeof entry.cdb);
  entry.outcome = outcome;
  entry.status = outcome == SC_PICO_SCSI_OK ? 0x00 : SC_PICO_SCSI_NO_BYTE;
  entry.asked_bytes = 7200;
  entry.moved_bytes = outcome == SC_PICO_SCSI_OK ? 7200 : 3000;
  entry.elapsed_us = 900;
  entry.asserted_lines_at_the_end = lines;
  return entry;
}

static void test_one_wedge_is_kept_until_a_good_command(void) {
  sc_pico_diary diary;
  memset(&diary, 0, sizeof diary);
  uint32_t held = SC_PICO_SCSI_LINE_BSY | SC_PICO_SCSI_LINE_IO;
  sc_pico_diary_entry good = entry_of(1, SC_PICO_SCSI_OK, 0);
  sc_pico_diary_entry stuck = entry_of(2, SC_PICO_SCSI_TIMEOUT, held);
  sc_pico_diary_entry freed = entry_of(3, SC_PICO_SCSI_TIMEOUT, 0);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &good, false) == false);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &freed, false) == false);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &stuck, true));
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &stuck, true) == false);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &good, false) == false);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &stuck, true));
  CHECK(diary.outcome_counts[SC_PICO_SCSI_OK] == 2);
  CHECK(diary.outcome_counts[SC_PICO_SCSI_TIMEOUT] == 4);
}

static void test_the_wedge_text_lists_the_last_8_commands_oldest_first(void) {
  sc_pico_diary diary;
  memset(&diary, 0, sizeof diary);
  for(uint32_t index = 0; index < 11; index++) {
    sc_pico_diary_entry good = entry_of(100 + index, SC_PICO_SCSI_OK, 0);
    sc_pico_diary_note_is_worth_keeping(&diary, &good, false);
  }
  sc_pico_diary_entry stuck =
    entry_of(200, SC_PICO_SCSI_TIMEOUT,
             SC_PICO_SCSI_LINE_BSY | SC_PICO_SCSI_LINE_IO | 0x3a);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &stuck, true));
  char out[2048];
  sc_pico_diary_write_wedge_text(&diary, out, sizeof out);
  CHECK(strncmp(out,
                "commands since start: ok 11, no select 0, timeout 1, "
                "parity 0, overrun 0, phase 0, bad request 0\n"
                "last 8 commands, oldest first:\n"
                "104 ms cdb 28 00 00 00 28 00 00 1c 20 00: ok status 00, "
                "7200 of 7200 bytes, 900 us, lines data 00\n",
                strlen("commands since start: ok 11, no select 0, timeout 1, "
                       "parity 0, overrun 0, phase 0, bad request 0\n"
                       "last 8 commands, oldest first:\n"
                       "104 ms cdb 28 00 00 00 28 00 00 1c 20 00: ok status "
                       "00, 7200 of 7200 bytes, 900 us, lines data 00\n")) ==
        0);
  CHECK(strstr(out,
               "200 ms cdb 28 00 00 00 28 00 00 1c 20 00: timeout status "
               "ff, 3000 of 7200 bytes, 900 us, lines BSY I/O data 3a\n") !=
        NULL);
  CHECK(strstr(out, "103 ms") == NULL);
}

static void test_a_small_buffer_is_cut_and_ended(void) {
  sc_pico_diary diary;
  memset(&diary, 0, sizeof diary);
  char out[16];
  memset(out, 'x', sizeof out);
  size_t length = sc_pico_diary_write_counts(&diary, out, sizeof out);
  CHECK(length == sizeof out - 1);
  CHECK(out[sizeof out - 1] == '\0');
  CHECK(strcmp(out, "ok 0, no select") == 0);
}

static sc_pico_scsi_drain drain_of(sc_pico_scsi_bus_check check,
                                   uint32_t bytes) {
  sc_pico_scsi_drain drain;
  memset(&drain, 0, sizeof drain);
  drain.check = check;
  drain.bytes = bytes;
  drain.status = 0x00;
  drain.phases_seen = (1u << 1) | (1u << 3) | (1u << 7);
  for(uint32_t index = 0; index < SC_PICO_SCSI_DRAIN_KEPT_BYTES; index++)
    drain.first_bytes[index] = (uint8_t)(0xa0 + index);
  drain.asserted_lines_at_the_end =
    SC_PICO_SCSI_LINE_BSY | SC_PICO_SCSI_LINE_REQ | 0x41;
  return drain;
}

static void test_a_drain_is_kept_though_its_command_went_well(void) {
  sc_pico_diary diary;
  memset(&diary, 0, sizeof diary);
  sc_pico_diary_entry good = entry_of(7, SC_PICO_SCSI_OK, 0);
  good.drain = drain_of(SC_PICO_SCSI_BUS_DRAINED, 58);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &good, false));
  char out[1024];
  sc_pico_diary_write_wedge_text(&diary, out, sizeof out);
  CHECK(strstr(out,
               "last 1 commands, oldest first:\n"
               "7 ms drained an orphaned transfer: 58 bytes, status 00, "
               "phases data-in status message-in, first bytes a0 a1 a2 a3 "
               "a4 a5 a6 a7\n"
               "7 ms cdb 28 ") != NULL);
  sc_pico_diary_entry plain = entry_of(8, SC_PICO_SCSI_OK, 0);
  CHECK(sc_pico_diary_note_is_worth_keeping(&diary, &plain, false) == false);
}

static void test_each_bus_check_reads_as_one_line(void) {
  char out[256];
  sc_pico_scsi_drain drain = drain_of(SC_PICO_SCSI_BUS_WAS_FREE, 0);
  sc_pico_diary_write_drain_text(&drain, out, sizeof out);
  CHECK(strcmp(out, "bus free") == 0);
  drain = drain_of(SC_PICO_SCSI_BUS_DRAINED, 3);
  drain.phases_seen = 1u << 7;
  drain.status = SC_PICO_SCSI_NO_BYTE;
  sc_pico_diary_write_drain_text(&drain, out, sizeof out);
  CHECK(strcmp(out,
               "drained an orphaned transfer: 3 bytes, status ff, "
               "phases message-in, first bytes a0 a1 a2") == 0);
  drain = drain_of(SC_PICO_SCSI_BUS_WAITS_FOR_DATA_FROM_US, 0);
  drain.phases_seen = 1u << 0;
  sc_pico_diary_write_drain_text(&drain, out, sizeof out);
  CHECK(strcmp(out,
               "draining an orphaned transfer: 0 bytes, status 00, phases "
               "data-out, first bytes; the scanner is stuck waiting for "
               "data, sent none: power-cycle it; the bus stays busy, lines "
               "BSY REQ data 41") == 0);
  drain = drain_of(SC_PICO_SCSI_BUS_STAYS_BUSY, 65551);
  sc_pico_diary_write_drain_text(&drain, out, sizeof out);
  CHECK(strcmp(out,
               "draining an orphaned transfer: 65551 bytes, status 00, "
               "phases data-in status message-in, first bytes a0 a1 a2 a3 "
               "a4 a5 a6 a7; the bus stays busy, lines BSY REQ data 41") == 0);
}

static void test_the_longest_status_line_stays_under_its_limit(void) {
  sc_pico_diary diary;
  char counts[SC_PLATFORM_STATUS_LINE_MAX];
  memset(&diary, 0, sizeof diary);
  for(uint32_t outcome = 0; outcome < SC_PICO_DIARY_OUTCOMES; outcome++)
    diary.outcome_counts[outcome] = 9999;
  sc_pico_diary_write_counts(&diary, counts, sizeof counts);
  int length = snprintf(
    NULL, 0, SC_PLATFORM_LONGEST_STATUS_LINE_START SC_PICO_STATUS_FORMAT,
    999999u, (unsigned)SC_PICO_CORE0_STACK_BYTES,
    (unsigned)SC_PICO_CORE0_STACK_BYTES, (unsigned)SC_PICO_CORE1_STACK_BYTES,
    (unsigned)SC_PICO_CORE1_STACK_BYTES, 4u, 8u, -100L, "down", counts);
  if(length > SC_PLATFORM_STATUS_LINE_MAX)
    fprintf(stderr, "the longest status line has %d characters\n", length);
  CHECK(length <= SC_PLATFORM_STATUS_LINE_MAX);
}

int main(void) {
  test_the_longest_status_line_stays_under_its_limit();
  test_no_wait_before_the_first_read_or_after_a_full_line();
  test_a_short_reply_before_any_full_line_waits_1_ms();
  test_a_short_reply_waits_a_quarter_of_the_line_interval();
  test_slow_lines_wait_at_most_25_ms();
  test_the_interval_follows_a_quarter_of_each_change();
  test_the_interval_survives_the_clock_wrap();
  test_one_wedge_is_kept_until_a_good_command();
  test_the_wedge_text_lists_the_last_8_commands_oldest_first();
  test_a_small_buffer_is_cut_and_ended();
  test_a_drain_is_kept_though_its_command_went_well();
  test_each_bus_check_reads_as_one_line();
  return TEST_DONE();
}
