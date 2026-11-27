/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_ledger: the 16-byte record (pinned), the 4-record ring (the oldest
 * pushed out), the run's boot id on every record, and the scan label's
 * FNV-1a hash (pinned to the published test vectors). */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_ledger.h"
#include "test/ftest.h"

/* the run's boot id */
#define SOME_BOOT 0xC0FFEE01u

static sc_ledger g_ledger;

/* an ended share task id on scan "a", frame id + 1 */
static sc_ledger_record make_record(uint16_t id) {
  sc_ledger_record record;
  memset(&record, 0, sizeof record);
  /* added as 0: the ledger puts its own run in */
  record.boot = 0;
  record.scan_hash = sc_ledger_hash_label("a");
  record.id = id;
  /* safe: the tests' ids are small */
  record.frame = (uint16_t)(id + 1);
  record.kind = SC_TASK_SHARE;
  record.result = SC_TASK_DONE;
  record.reason = SC_END_NONE;
  record.flags = SC_LEDGER_WHOLE;
  return record;
}

/* the record is the user's 16 bytes, its fields where they belong */
static void test_record(void) {
  CHECK(sizeof(sc_ledger_record) == 16);
  CHECK(SC_LEDGER_TASKS == 4);
  /* the enums fit their byte */
  CHECK(SC_END_OUTPUT < 256 && SC_TASK_STOPPED < 256);
}

/* the published FNV-1a 32-bit vectors */
static void test_hash(void) {
  CHECK(sc_ledger_hash_label("") == 0x811C9DC5u);
  CHECK(sc_ledger_hash_label("a") == 0xE40C292Cu);
  CHECK(sc_ledger_hash_label("foobar") == 0xBF9CF968u);
  /* a page's scan id */
  CHECK(sc_ledger_hash_label("2026-11-26_001") !=
        sc_ledger_hash_label("2026-11-26_002"));
}

static void test_ring(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  sc_ledger_init(&g_ledger, SOME_BOOT);
  CHECK(sc_ledger_read(&g_ledger, records) == 0);
  for(uint16_t id = 1; id <= 3; id++) {
    sc_ledger_record record = make_record(id);
    sc_ledger_add(&g_ledger, &record);
  }
  CHECK(sc_ledger_read(&g_ledger, records) == 3);
  CHECK(records[0].id == 1 && records[2].id == 3);
  CHECK(records[0].boot == SOME_BOOT && records[2].boot == SOME_BOOT);
  CHECK(records[1].frame == 3);
  CHECK(records[1].scan_hash == sc_ledger_hash_label("a"));
  CHECK(records[1].flags == SC_LEDGER_WHOLE);
  /* a stopped one; then past 4: the oldest goes, oldest first still */
  sc_ledger_record stopped = make_record(4);
  stopped.result = SC_TASK_STOPPED;
  stopped.reason = SC_END_JOB_ENDED;
  stopped.flags = 0;
  sc_ledger_add(&g_ledger, &stopped);
  sc_ledger_record fifth = make_record(5);
  sc_ledger_add(&g_ledger, &fifth);
  CHECK(sc_ledger_read(&g_ledger, records) == SC_LEDGER_TASKS);
  CHECK(records[0].id == 2 && records[1].id == 3);
  CHECK(records[2].id == 4 && records[3].id == 5);
  CHECK(records[2].result == SC_TASK_STOPPED);
  CHECK(records[2].reason == SC_END_JOB_ENDED);
  CHECK(records[2].flags == 0);
  /* many more: always the last 4 */
  for(uint16_t id = 6; id <= 103; id++) {
    sc_ledger_record record = make_record(id);
    sc_ledger_add(&g_ledger, &record);
  }
  CHECK(sc_ledger_read(&g_ledger, records) == SC_LEDGER_TASKS);
  CHECK(records[0].id == 100 && records[3].id == 103);
  sc_ledger_destroy(&g_ledger);
  /* a new run: empty, its own boot id */
  sc_ledger_init(&g_ledger, SOME_BOOT + 1);
  CHECK(sc_ledger_read(&g_ledger, records) == 0);
  sc_ledger_record first = make_record(1);
  sc_ledger_add(&g_ledger, &first);
  CHECK(sc_ledger_read(&g_ledger, records) == 1);
  CHECK(records[0].boot == SOME_BOOT + 1 && records[0].id == 1);
  sc_ledger_destroy(&g_ledger);
}

/* the words the JSON spells the numbers with */
static void test_words(void) {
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
  test_record();
  test_hash();
  test_ring();
  test_words();
  return TEST_DONE();
}
