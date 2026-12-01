/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <hardware/sync.h>
#include <pico/flash.h>
#include <pico/multicore.h>
#include <pico/mutex.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_flash.h"
#include "sc_pico_runtime.h"
#include "sc_thread.h"

static bool is_core1_started;
static sc_thread* core1_thread;

void sc_lock_init(sc_lock* lock) { mutex_init(&lock->mutex); }

void sc_lock_destroy(sc_lock* lock) { (void)lock; }

void sc_lock_take(sc_lock* lock) { mutex_enter_blocking(&lock->mutex); }

void sc_lock_give(sc_lock* lock) { mutex_exit(&lock->mutex); }

void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms) {
  absolute_time_t deadline = make_timeout_time_ms(timeout_ms);
  mutex_exit(&lock->mutex);
  /* the exit's own event (mutex_exit sends one) taken first, or the
   * wait would end at once: an event of our own makes sure one is set,
   * the wfe takes it without sleeping. A wake in these few
   * instructions is lost to it, which costs one timeout at most (every
   * caller waits in a loop that looks again) */
  __sev();
  __wfe();
  best_effort_wfe_or_timeout(deadline);
  mutex_enter_blocking(&lock->mutex);
}

void sc_lock_wake(sc_lock* lock) {
  (void)lock;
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
