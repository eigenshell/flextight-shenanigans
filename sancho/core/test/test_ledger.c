/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_label.h"
#include "sc_ledger.h"
#include "test/ftest.h"

#define SOME_RUN_BOOT_ID 0xC0FFEE01u

static sc_ledger g_ledger;

static sc_ledger_record make_ended_scan_of_a_frame_id_plus_1(
  uint16_t id_below_uint16_max) {
  uint16_t id = id_below_uint16_max;
  sc_ledger_record record;
  memset(&record, 0, sizeof record);
  record.boot_id = 0;
  record.strip_label_hash = ft_hash_label("a", 1);
  record.task_id = id;
  record.first_frame_or_0 = (uint16_t)(id + 1);
  record.task_kind = SC_TASK_SCAN;
  record.end_state = SC_TASK_DONE;
  record.end_reason = SC_END_NONE;
  record.flags = SC_LEDGER_FLAG_ENDED_WHOLE;
  return record;
}

static void
test_record_is_20_bytes_with_the_whole_task_id_and_its_enums_fit_a_byte(void) {
  CHECK(sizeof(sc_ledger_record) == 20);
  CHECK(SC_LEDGER_TASKS == 4);
  CHECK(SC_END_PAGE_FELL_BEHIND < 256 && SC_TASK_STOPPED < 256);
}

static void test_ring_reads_oldest_first_each_with_the_run_boot_id(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  sc_ledger_init(&g_ledger, SOME_RUN_BOOT_ID);
  CHECK(sc_ledger_read(&g_ledger, records) == 0);
  for(uint16_t id = 1; id <= 3; id++) {
    sc_ledger_record record = make_ended_scan_of_a_frame_id_plus_1(id);
    sc_ledger_add(&g_ledger, &record);
  }
  CHECK(sc_ledger_read(&g_ledger, records) == 3);
  CHECK(records[0].task_id == 1 && records[2].task_id == 3);
  CHECK(records[0].boot_id == SOME_RUN_BOOT_ID &&
        records[2].boot_id == SOME_RUN_BOOT_ID);
  CHECK(records[1].first_frame_or_0 == 3);
  CHECK(records[1].strip_label_hash == ft_hash_label("a", 1));
  CHECK(records[1].flags == SC_LEDGER_FLAG_ENDED_WHOLE);
}

static void test_ring_past_four_pushes_the_oldest_out(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  sc_ledger_record stopped = make_ended_scan_of_a_frame_id_plus_1(4);
  stopped.end_state = SC_TASK_STOPPED;
  stopped.end_reason = SC_END_JOB_ENDED;
  stopped.flags = 0;
  sc_ledger_add(&g_ledger, &stopped);
  sc_ledger_record fifth = make_ended_scan_of_a_frame_id_plus_1(5);
  sc_ledger_add(&g_ledger, &fifth);
  CHECK(sc_ledger_read(&g_ledger, records) == SC_LEDGER_TASKS);
  CHECK(records[0].task_id == 2 && records[1].task_id == 3);
  CHECK(records[2].task_id == 4 && records[3].task_id == 5);
  CHECK(records[2].end_state == SC_TASK_STOPPED);
  CHECK(records[2].end_reason == SC_END_JOB_ENDED);
  CHECK(records[2].flags == 0);
}

static void test_ring_always_keeps_the_last_four(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  for(uint16_t id = 6; id <= 103; id++) {
    sc_ledger_record record = make_ended_scan_of_a_frame_id_plus_1(id);
    sc_ledger_add(&g_ledger, &record);
  }
  CHECK(sc_ledger_read(&g_ledger, records) == SC_LEDGER_TASKS);
  CHECK(records[0].task_id == 100 && records[3].task_id == 103);
  sc_ledger_destroy(&g_ledger);
}

static void test_new_run_starts_empty_with_its_own_boot_id(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  sc_ledger_init(&g_ledger, SOME_RUN_BOOT_ID + 1);
  CHECK(sc_ledger_read(&g_ledger, records) == 0);
  sc_ledger_record first = make_ended_scan_of_a_frame_id_plus_1(1);
  sc_ledger_add(&g_ledger, &first);
  CHECK(sc_ledger_read(&g_ledger, records) == 1);
  CHECK(records[0].boot_id == SOME_RUN_BOOT_ID + 1 && records[0].task_id == 1);
  sc_ledger_destroy(&g_ledger);
}

static void test_end_reason_words_the_json_spells(void) {
  CHECK(strcmp(sc_end_reason_word(SC_END_NONE), "") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_DELETED), "deleted") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_JOB_ENDED), "job ended") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_QUEUE_STOPPED),
               "the scan server stopped") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_NO_ANSWER),
               "focus was not found in time") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_SCAN_FAILED), "scan failed") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_REFUSED),
               "the scanner refused the scan") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_OUTPUT), "could not save") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_PAGE_FELL_BEHIND),
               "this computer fell behind the scanner") == 0);
  CHECK(strcmp(sc_end_reason_word(
                 SC_END_RESOLUTION_NOT_SUPPORTED_BY_DETECTED_HOLDER),
               "resolution not supported by detected holder, select lower "
               "ppi and try again") == 0);
}

int main(void) {
  test_record_is_20_bytes_with_the_whole_task_id_and_its_enums_fit_a_byte();
  test_ring_reads_oldest_first_each_with_the_run_boot_id();
  test_ring_past_four_pushes_the_oldest_out();
  test_ring_always_keeps_the_last_four();
  test_new_run_starts_empty_with_its_own_boot_id();
  test_end_reason_words_the_json_spells();
  return TEST_DONE();
}
