/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "sc_thread.h"
#include "test/ftest.h"

#define NAME_MAX_BYTES 32

static uint32_t g_failures;
static char g_held_name[NAME_MAX_BYTES];
static char g_taken_name[NAME_MAX_BYTES];

static void note_failure(const char* held_name, const char* taken_name) {
  g_failures++;
  snprintf(g_held_name, sizeof g_held_name, "%s", held_name);
  snprintf(g_taken_name, sizeof g_taken_name, "%s", taken_name);
}

static void forget_failures(void) {
  g_failures = 0;
  g_held_name[0] = '\0';
  g_taken_name[0] = '\0';
}

static void test_a_lock_taken_while_another_is_held_fails_with_both_names(
  void) {
  sc_lock queue, events;
  sc_lock_init(&queue, "queue", SC_LOCK_HELD_ALONE);
  sc_lock_init(&events, "events", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  forget_failures();
  sc_lock_take(&queue);
  sc_lock_take(&events);
  sc_lock_give(&events);
  sc_lock_give(&queue);
  CHECK(g_failures == 1);
  CHECK(strcmp(g_held_name, "queue") == 0);
  CHECK(strcmp(g_taken_name, "events") == 0);
  sc_lock_destroy(&events);
  sc_lock_destroy(&queue);
}

static void test_locks_taken_one_after_the_other_never_fail(void) {
  sc_lock queue, ledger;
  sc_lock_init(&queue, "queue", SC_LOCK_HELD_ALONE);
  sc_lock_init(&ledger, "ledger", SC_LOCK_HELD_ALONE);
  forget_failures();
  sc_lock_take(&queue);
  sc_lock_give(&queue);
  sc_lock_take(&ledger);
  sc_lock_wait(&ledger, 1);
  sc_lock_give(&ledger);
  sc_lock_take(&queue);
  sc_lock_give(&queue);
  CHECK(g_failures == 0);
  sc_lock_destroy(&ledger);
  sc_lock_destroy(&queue);
}

static void test_a_lock_marked_so_may_nest_under_the_scanner_lock(void) {
  sc_lock scanner, data;
  sc_lock_init(&scanner, "scanner", SC_LOCK_SCANNER);
  sc_lock_init(&data, "data ring", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  forget_failures();
  sc_lock_take(&scanner);
  sc_lock_take(&data);
  sc_lock_wait(&data, 1);
  sc_lock_give(&data);
  sc_lock_give(&scanner);
  CHECK(g_failures == 0);
  sc_lock_destroy(&data);
  sc_lock_destroy(&scanner);
}

static void test_an_unmarked_lock_under_the_scanner_lock_fails(void) {
  sc_lock scanner, ledger;
  sc_lock_init(&scanner, "scanner", SC_LOCK_SCANNER);
  sc_lock_init(&ledger, "ledger", SC_LOCK_HELD_ALONE);
  forget_failures();
  sc_lock_take(&scanner);
  sc_lock_take(&ledger);
  sc_lock_give(&ledger);
  sc_lock_give(&scanner);
  CHECK(g_failures == 1);
  CHECK(strcmp(g_held_name, "scanner") == 0);
  CHECK(strcmp(g_taken_name, "ledger") == 0);
  sc_lock_destroy(&ledger);
  sc_lock_destroy(&scanner);
}

static void test_the_scanner_lock_under_another_lock_fails(void) {
  sc_lock scanner, events;
  sc_lock_init(&scanner, "scanner", SC_LOCK_SCANNER);
  sc_lock_init(&events, "events", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  forget_failures();
  sc_lock_take(&events);
  sc_lock_take(&scanner);
  sc_lock_give(&scanner);
  sc_lock_give(&events);
  CHECK(g_failures == 1);
  CHECK(strcmp(g_held_name, "events") == 0);
  CHECK(strcmp(g_taken_name, "scanner") == 0);
  sc_lock_destroy(&events);
  sc_lock_destroy(&scanner);
}

static void test_two_locks_under_the_scanner_lock_at_once_fail(void) {
  sc_lock scanner, data, events;
  sc_lock_init(&scanner, "scanner", SC_LOCK_SCANNER);
  sc_lock_init(&data, "data ring", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  sc_lock_init(&events, "events", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  forget_failures();
  sc_lock_take(&scanner);
  sc_lock_take(&data);
  sc_lock_take(&events);
  sc_lock_give(&events);
  sc_lock_give(&data);
  sc_lock_give(&scanner);
  CHECK(g_failures == 1);
  CHECK(strcmp(g_held_name, "data ring") == 0);
  CHECK(strcmp(g_taken_name, "events") == 0);
  sc_lock_destroy(&events);
  sc_lock_destroy(&data);
  sc_lock_destroy(&scanner);
}

typedef struct holder {
  sc_lock* lock;
  sc_atomic_flag is_held;
} holder;

static void take_and_give_on_another_thread(void* argument) {
  holder* the_holder = argument;
  sc_lock_take(the_holder->lock);
  sc_atomic_flag_set(&the_holder->is_held);
  sc_lock_give(the_holder->lock);
}

static void test_each_thread_holds_its_own_locks(void) {
  sc_lock queue, ledger;
  sc_lock_init(&queue, "queue", SC_LOCK_HELD_ALONE);
  sc_lock_init(&ledger, "ledger", SC_LOCK_HELD_ALONE);
  forget_failures();
  holder the_holder = {&ledger, {0}};
  sc_lock_take(&queue);
  sc_thread thread;
  CHECK(sc_thread_start(&thread, take_and_give_on_another_thread,
                        &the_holder) == 0);
  sc_thread_join(&thread);
  sc_lock_give(&queue);
  CHECK(sc_atomic_flag_is_set(&the_holder.is_held));
  CHECK(g_failures == 0);
  sc_lock_destroy(&ledger);
  sc_lock_destroy(&queue);
}

int main(void) {
  sc_lock_failure_function* abort_with_both_names =
    sc_lock_set_failure(note_failure);
  test_a_lock_taken_while_another_is_held_fails_with_both_names();
  test_locks_taken_one_after_the_other_never_fail();
  test_a_lock_marked_so_may_nest_under_the_scanner_lock();
  test_an_unmarked_lock_under_the_scanner_lock_fails();
  test_the_scanner_lock_under_another_lock_fails();
  test_two_locks_under_the_scanner_lock_at_once_fail();
  test_each_thread_holds_its_own_locks();
  sc_lock_set_failure(abort_with_both_names);
  return TEST_DONE();
}
