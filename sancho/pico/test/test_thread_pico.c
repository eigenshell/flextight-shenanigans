/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <hardware/sync.h>
#include <pico/flash.h>
#include <pico/multicore.h>
#include <pico/mutex.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "sc_pico_flash.h"
#include "sc_pico_runtime.h"
#include "sc_thread.h"
#include "test/ftest.h"

#define WAIT_MS 1000

uint32_t sc_pico_core1_stack[SC_PICO_CORE1_STACK_BYTES / sizeof(uint32_t)];

static bool g_is_event_set;
static uint32_t g_timeouts;
static sc_lock* g_wake_on_next_unlock;

void __sev(void) { g_is_event_set = true; }

void __wfe(void) { g_is_event_set = false; }

static void wake_as_the_other_core(sc_lock* lock) {
  sc_lock_take(lock);
  sc_lock_wake(lock);
  sc_lock_give(lock);
}

void mutex_init(mutex_t* mutex) { mutex->is_owned = false; }

void mutex_enter_blocking(mutex_t* mutex) {
  CHECK(mutex->is_owned == false);
  mutex->is_owned = true;
}

void mutex_exit(mutex_t* mutex) {
  CHECK(mutex->is_owned);
  mutex->is_owned = false;
  __sev();
  sc_lock* lock = g_wake_on_next_unlock;
  g_wake_on_next_unlock = NULL;
  if(lock != NULL) wake_as_the_other_core(lock);
}

absolute_time_t make_timeout_time_ms(uint32_t ms) { return ms; }

bool best_effort_wfe_or_timeout(absolute_time_t deadline) {
  (void)deadline;
  if(g_is_event_set) {
    g_is_event_set = false;
    return false;
  }
  g_timeouts++;
  return true;
}

void tight_loop_contents(void) {}

bool flash_safe_execute_core_init(void) { return true; }

void multicore_launch_core1_with_stack(void (*entry)(void), uint32_t* stack,
                                       size_t stack_bytes) {
  (void)entry;
  (void)stack;
  (void)stack_bytes;
}

void sc_pico_flash_note_core1_pausable(void) {}

bool sc_pico_flash_is_core1_running(void) { return true; }

static void start_waiting(sc_lock* lock) {
  sc_lock_init(lock, "test", SC_LOCK_HELD_ALONE);
  g_is_event_set = false;
  g_timeouts = 0;
  sc_lock_take(lock);
}

static void test_a_wake_between_the_unlock_and_the_sleep_ends_the_wait(void) {
  sc_lock lock;
  start_waiting(&lock);
  g_wake_on_next_unlock = &lock;
  sc_lock_wait(&lock, WAIT_MS);
  CHECK(g_wake_on_next_unlock == NULL);
  CHECK(g_timeouts == 0);
  CHECK(lock.mutex.is_owned);
  sc_lock_give(&lock);
}

static void test_a_wait_nobody_wakes_ends_at_its_timeout(void) {
  sc_lock lock;
  start_waiting(&lock);
  sc_lock_wait(&lock, WAIT_MS);
  CHECK(g_timeouts == 1);
  CHECK(lock.mutex.is_owned);
  sc_lock_give(&lock);
}

static void test_a_wake_before_the_wait_does_not_end_it(void) {
  sc_lock lock;
  start_waiting(&lock);
  sc_lock_wake(&lock);
  sc_lock_wait(&lock, WAIT_MS);
  CHECK(g_timeouts == 1);
  sc_lock_give(&lock);
}

int main(void) {
  test_a_wake_between_the_unlock_and_the_sleep_ends_the_wait();
  test_a_wait_nobody_wakes_ends_at_its_timeout();
  test_a_wake_before_the_wait_does_not_end_it();
  return TEST_DONE();
}
