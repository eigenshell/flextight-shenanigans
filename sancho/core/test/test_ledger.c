/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_ledger.h"
#include "test/ftest.h"

#define SOME_RUN_BOOT_ID 0xC0FFEE01u

static sc_ledger g_ledger;

static sc_ledger_record make_ended_share_on_scan_a_frame_id_plus_1(
  uint16_t id_below_uint16_max) {
  uint16_t id = id_below_uint16_max;
  sc_ledger_record record;
  memset(&record, 0, sizeof record);
  record.boot_id = 0;
  record.strip_label_hash = sc_ledger_hash_label("a");
  record.task_id_low_16_bits = id;
  record.first_frame_or_0 = (uint16_t)(id + 1);
  record.task_kind = SC_TASK_SHARE;
  record.end_state = SC_TASK_DONE;
  record.end_reason = SC_END_NONE;
  record.flags = SC_LEDGER_FLAG_ENDED_WHOLE;
  return record;
}

static void test_record_is_16_bytes_and_its_enums_fit_a_byte(void) {
  CHECK(sizeof(sc_ledger_record) == 16);
  CHECK(SC_LEDGER_TASKS == 4);
  CHECK(SC_END_OUTPUT < 256 && SC_TASK_STOPPED < 256);
}

static void test_hash_matches_published_fnv1a_32_vectors(void) {
  CHECK(sc_ledger_hash_label("") == 0x811C9DC5u);
  CHECK(sc_ledger_hash_label("a") == 0xE40C292Cu);
  CHECK(sc_ledger_hash_label("foobar") == 0xBF9CF968u);
}

static void test_neighbouring_scan_ids_hash_apart(void) {
  CHECK(sc_ledger_hash_label("2026-11-26_001") !=
        sc_ledger_hash_label("2026-11-26_002"));
}

static void test_ring_reads_oldest_first_each_with_the_run_boot_id(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  sc_ledger_init(&g_ledger, SOME_RUN_BOOT_ID);
  CHECK(sc_ledger_read(&g_ledger, records) == 0);
  for(uint16_t id = 1; id <= 3; id++) {
    sc_ledger_record record = make_ended_share_on_scan_a_frame_id_plus_1(id);
    sc_ledger_add(&g_ledger, &record);
  }
  CHECK(sc_ledger_read(&g_ledger, records) == 3);
  CHECK(records[0].task_id_low_16_bits == 1 &&
        records[2].task_id_low_16_bits == 3);
  CHECK(records[0].boot_id == SOME_RUN_BOOT_ID &&
        records[2].boot_id == SOME_RUN_BOOT_ID);
  CHECK(records[1].first_frame_or_0 == 3);
  CHECK(records[1].strip_label_hash == sc_ledger_hash_label("a"));
  CHECK(records[1].flags == SC_LEDGER_FLAG_ENDED_WHOLE);
}

static void test_ring_past_four_pushes_the_oldest_out(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  sc_ledger_record stopped = make_ended_share_on_scan_a_frame_id_plus_1(4);
  stopped.end_state = SC_TASK_STOPPED;
  stopped.end_reason = SC_END_JOB_ENDED;
  stopped.flags = 0;
  sc_ledger_add(&g_ledger, &stopped);
  sc_ledger_record fifth = make_ended_share_on_scan_a_frame_id_plus_1(5);
  sc_ledger_add(&g_ledger, &fifth);
  CHECK(sc_ledger_read(&g_ledger, records) == SC_LEDGER_TASKS);
  CHECK(records[0].task_id_low_16_bits == 2 &&
        records[1].task_id_low_16_bits == 3);
  CHECK(records[2].task_id_low_16_bits == 4 &&
        records[3].task_id_low_16_bits == 5);
  CHECK(records[2].end_state == SC_TASK_STOPPED);
  CHECK(records[2].end_reason == SC_END_JOB_ENDED);
  CHECK(records[2].flags == 0);
}

static void test_ring_always_keeps_the_last_four(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  for(uint16_t id = 6; id <= 103; id++) {
    sc_ledger_record record = make_ended_share_on_scan_a_frame_id_plus_1(id);
    sc_ledger_add(&g_ledger, &record);
  }
  CHECK(sc_ledger_read(&g_ledger, records) == SC_LEDGER_TASKS);
  CHECK(records[0].task_id_low_16_bits == 100 &&
        records[3].task_id_low_16_bits == 103);
  sc_ledger_destroy(&g_ledger);
}

static void test_new_run_starts_empty_with_its_own_boot_id(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  sc_ledger_init(&g_ledger, SOME_RUN_BOOT_ID + 1);
  CHECK(sc_ledger_read(&g_ledger, records) == 0);
  sc_ledger_record first = make_ended_share_on_scan_a_frame_id_plus_1(1);
  sc_ledger_add(&g_ledger, &first);
  CHECK(sc_ledger_read(&g_ledger, records) == 1);
  CHECK(records[0].boot_id == SOME_RUN_BOOT_ID + 1 &&
        records[0].task_id_low_16_bits == 1);
  sc_ledger_destroy(&g_ledger);
}

static void test_end_reason_words_the_json_spells(void) {
  CHECK(strcmp(sc_end_reason_word(SC_END_NONE), "") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_DELETED), "deleted") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_JOB_ENDED), "job ended") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_QUEUE_STOPPED), "queue stopped") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_NO_ANSWER), "no focus answer") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_SCAN_FAILED), "scan failed") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_REFUSED), "refused") == 0);
  CHECK(strcmp(sc_end_reason_word(SC_END_OUTPUT), "output: cannot open") == 0);
}

int main(void) {
  test_record_is_16_bytes_and_its_enums_fit_a_byte();
  test_hash_matches_published_fnv1a_32_vectors();
  test_neighbouring_scan_ids_hash_apart();
  test_ring_reads_oldest_first_each_with_the_run_boot_id();
  test_ring_past_four_pushes_the_oldest_out();
  test_ring_always_keeps_the_last_four();
  test_new_run_starts_empty_with_its_own_boot_id();
  test_end_reason_words_the_json_spells();
  return TEST_DONE();
}
