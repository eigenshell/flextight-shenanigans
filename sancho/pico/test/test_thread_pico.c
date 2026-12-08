/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <hardware/sync.h>
#include <hardware/timer.h>
#include <pico/flash.h>
#include <pico/multicore.h>
#include <pico/mutex.h>
#include <pico/platform.h>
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
#define CORE1S_FAKE_ALARM 2

uint32_t sc_pico_core1_stack[SC_PICO_CORE1_STACK_BYTES / sizeof(uint32_t)];

static bool g_is_event_set;
static uint32_t g_timeouts;
static sc_lock* g_wake_on_next_unlock;
static mutex_t* g_freed_without_a_wake_on_next_timeout;
static unsigned int g_core;
static uint32_t g_alarm_claims;
static uint32_t g_alarm_targets;
static uint32_t g_alarm_cancels;
static hardware_alarm_callback_t g_alarm_callback;
static bool g_is_deadline_reached;

unsigned int get_core_num(void) { return g_core; }

int hardware_alarm_claim_unused(bool required) {
  CHECK(required);
  CHECK(g_core == 1);
  g_alarm_claims++;
  return CORE1S_FAKE_ALARM;
}

void hardware_alarm_set_callback(unsigned int alarm_num,
                                 hardware_alarm_callback_t callback) {
  CHECK(alarm_num == CORE1S_FAKE_ALARM);
  CHECK(g_core == 1);
  g_alarm_callback = callback;
}

bool hardware_alarm_set_target(unsigned int alarm_num, absolute_time_t t) {
  (void)t;
  CHECK(alarm_num == CORE1S_FAKE_ALARM);
  g_alarm_targets++;
  return false;
}

void hardware_alarm_cancel(unsigned int alarm_num) {
  CHECK(alarm_num == CORE1S_FAKE_ALARM);
  g_alarm_cancels++;
}

bool time_reached(absolute_time_t t) {
  (void)t;
  return g_is_deadline_reached;
}

void __sev(void) { g_is_event_set = true; }

void __wfe(void) { g_is_event_set = false; }

static void wake_as_the_other_core(sc_lock* lock) {
  sc_lock_take(lock);
  sc_lock_wake(lock);
  sc_lock_give(lock);
}

void mutex_init(mutex_t* mutex) { mutex->is_owned = false; }

bool mutex_try_enter(mutex_t* mutex, uint32_t* owner_out) {
  CHECK(owner_out == NULL);
  if(mutex->is_owned) return false;
  mutex->is_owned = true;
  return true;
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
  CHECK(g_core == 0);
  if(g_is_event_set) {
    g_is_event_set = false;
    return false;
  }
  g_timeouts++;
  if(g_freed_without_a_wake_on_next_timeout != NULL) {
    g_freed_without_a_wake_on_next_timeout->is_owned = false;
    g_freed_without_a_wake_on_next_timeout = NULL;
  }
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

static void start_waiting_on_core(sc_lock* lock, unsigned int core) {
  g_core = core;
  sc_lock_init(lock, "test", SC_LOCK_HELD_ALONE);
  g_is_event_set = false;
  g_timeouts = 0;
  g_alarm_targets = 0;
  g_alarm_cancels = 0;
  g_is_deadline_reached = false;
  sc_lock_take(lock);
}

static void start_waiting(sc_lock* lock) { start_waiting_on_core(lock, 0); }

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

static void test_a_lock_freed_without_a_wake_is_still_taken(void) {
  sc_lock lock;
  start_waiting(&lock);
  g_timeouts = 0;
  g_freed_without_a_wake_on_next_timeout = &lock.mutex;
  sc_lock_take(&lock);
  CHECK(g_timeouts == 1);
  CHECK(g_freed_without_a_wake_on_next_timeout == NULL);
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

static void test_core1_times_out_on_its_own_alarm_not_core0s_pool(void) {
  sc_lock lock;
  start_waiting_on_core(&lock, 1);
  g_is_deadline_reached = true;
  sc_lock_wait(&lock, WAIT_MS);
  CHECK(g_timeouts == 0);
  CHECK(g_alarm_targets == 1);
  CHECK(g_alarm_cancels == 1);
  CHECK(lock.mutex.is_owned);
  sc_lock_give(&lock);
}

static void test_core1s_alarm_wakes_core1_even_before_its_wfe(void) {
  CHECK(g_alarm_callback != NULL);
  g_is_event_set = false;
  g_alarm_callback(CORE1S_FAKE_ALARM);
  CHECK(g_is_event_set);
}

static void test_core1_claims_its_alarm_once(void) {
  sc_lock lock;
  start_waiting_on_core(&lock, 1);
  g_is_deadline_reached = true;
  sc_lock_wait(&lock, WAIT_MS);
  sc_lock_wait(&lock, WAIT_MS);
  CHECK(g_alarm_claims == 1);
  sc_lock_give(&lock);
}

static void test_a_wake_on_core1_ends_the_wait_and_its_alarm(void) {
  sc_lock lock;
  start_waiting_on_core(&lock, 1);
  g_wake_on_next_unlock = &lock;
  sc_lock_wait(&lock, WAIT_MS);
  CHECK(g_wake_on_next_unlock == NULL);
  CHECK(g_alarm_targets == 0);
  CHECK(g_alarm_cancels == 1);
  CHECK(lock.mutex.is_owned);
  sc_lock_give(&lock);
}

int main(void) {
  test_a_wake_between_the_unlock_and_the_sleep_ends_the_wait();
  test_a_lock_freed_without_a_wake_is_still_taken();
  test_a_wait_nobody_wakes_ends_at_its_timeout();
  test_a_wake_before_the_wait_does_not_end_it();
  test_core1_times_out_on_its_own_alarm_not_core0s_pool();
  test_core1s_alarm_wakes_core1_even_before_its_wfe();
  test_core1_claims_its_alarm_once();
  test_a_wake_on_core1_ends_the_wait_and_its_alarm();
  return TEST_DONE();
}
