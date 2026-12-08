/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <hardware/sync.h>
#include <hardware/timer.h>
#include <pico/flash.h>
#include <pico/multicore.h>
#include <pico/mutex.h>
#include <pico/platform.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_flash.h"
#include "sc_pico_runtime.h"
#include "sc_thread.h"

#define NO_ALARM_CLAIMED_YET (-1)
#define LOCK_RECHECK_MS_SO_A_LOST_WAKE_COSTS_NO_MORE 1

static bool is_core1_started;
static sc_thread* core1_thread;
static int core1s_own_alarm = NO_ALARM_CLAIMED_YET;

void sc_lock_init(sc_lock* lock, const char* name, sc_lock_nesting nesting) {
  (void)name;
  (void)nesting;
  mutex_init(&lock->mutex);
  lock->wake_count = 0;
}

void sc_lock_destroy(sc_lock* lock) { (void)lock; }

void sc_lock_give(sc_lock* lock) { mutex_exit(&lock->mutex); }

static bool is_on_core1(void) { return get_core_num() == 1; }

static void wake_core1_from_its_own_alarm(unsigned int alarm) {
  (void)alarm;
  __sev();
}

static void claim_on_core1_an_alarm_whose_irq_runs_on_core1(void) {
  if(core1s_own_alarm != NO_ALARM_CLAIMED_YET) return;
  core1s_own_alarm = hardware_alarm_claim_unused(true);
  hardware_alarm_set_callback((unsigned int)core1s_own_alarm,
                              wake_core1_from_its_own_alarm);
}

static bool wait_on_core1_without_core0s_default_alarm_pool(
  absolute_time_t deadline) {
  claim_on_core1_an_alarm_whose_irq_runs_on_core1();
  if(hardware_alarm_set_target((unsigned int)core1s_own_alarm, deadline))
    return true;
  __wfe();
  return time_reached(deadline);
}

static bool wait_on_core0_with_the_default_alarm_pool_it_owns(
  absolute_time_t deadline) {
  return best_effort_wfe_or_timeout(deadline);
}

static bool wait_for_an_event_or_the_deadline(absolute_time_t deadline) {
  if(is_on_core1())
    return wait_on_core1_without_core0s_default_alarm_pool(deadline);
  return wait_on_core0_with_the_default_alarm_pool_it_owns(deadline);
}

static void stop_core1s_own_alarm(void) {
  if(is_on_core1() && core1s_own_alarm != NO_ALARM_CLAIMED_YET)
    hardware_alarm_cancel((unsigned int)core1s_own_alarm);
}

static void take_rechecking_without_trusting_the_others_wake(sc_lock* lock) {
  if(mutex_try_enter(&lock->mutex, NULL)) return;
  do {
    wait_for_an_event_or_the_deadline(
      make_timeout_time_ms(LOCK_RECHECK_MS_SO_A_LOST_WAKE_COSTS_NO_MORE));
  } while(mutex_try_enter(&lock->mutex, NULL) == false);
  stop_core1s_own_alarm();
}

void sc_lock_take(sc_lock* lock) {
  take_rechecking_without_trusting_the_others_wake(lock);
}

static uint32_t read_wake_count(const sc_lock* lock) {
  return __atomic_load_n(&lock->wake_count, __ATOMIC_SEQ_CST);
}

void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms) {
  absolute_time_t deadline = make_timeout_time_ms(timeout_ms);
  uint32_t seen_wake_count = read_wake_count(lock);
  mutex_exit(&lock->mutex);
  bool is_timed_out = false;
  while(read_wake_count(lock) == seen_wake_count && is_timed_out == false) {
    is_timed_out = wait_for_an_event_or_the_deadline(deadline);
  }
  stop_core1s_own_alarm();
  take_rechecking_without_trusting_the_others_wake(lock);
}

void sc_lock_wake(sc_lock* lock) {
  __atomic_add_fetch(&lock->wake_count, 1, __ATOMIC_SEQ_CST);
  __sev();
}

static void wait_until_core1_can_be_paused_for_flash(void) {
  while(sc_pico_flash_is_core1_running() == false) tight_loop_contents();
}

static void run_core1(void) {
  flash_safe_execute_core_init();
  sc_pico_flash_note_core1_pausable();
  core1_thread->function(core1_thread->argument);
  for(;;) __wfe();
}

int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument) {
  if(is_core1_started) return -1;
  thread->function = function;
  thread->argument = argument;
  core1_thread = thread;
  is_core1_started = true;
  multicore_launch_core1_with_stack(run_core1, sc_pico_core1_stack,
                                    sizeof sc_pico_core1_stack);
  wait_until_core1_can_be_paused_for_flash();
  return 0;
}

void sc_thread_join(sc_thread* thread) { (void)thread; }
