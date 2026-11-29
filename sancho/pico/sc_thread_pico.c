/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_thread.h on the RP2350: the SDK's mutex (both cores), a wait that
 * gives it up and sleeps until an event (wfe: a wake's sev, the
 * other core's mutex_exit) or its deadline (an alarm's), and one
 * thread, the executor, on core 1 with its own stack. Core 1 can be
 * paused for a flash write from core 0 (flash_safe_execute_core_init:
 * sc_pico_flash.c). Never wait on core 0: its loop serves everything
 * else (every wait there is 0 ms; sc_events, sc_data). */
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

static void run_core1(void) {
  /* core 0's flash writes pause this core while they run (its code is
   * read from flash) */
  flash_safe_execute_core_init();
  sc_pico_flash_note_core1();
  core1_thread->function(core1_thread->argument);
  /* the executor never returns; if it did, the core sleeps */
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
  /* no flash work until core 1 can be paused for it: before that,
   * sc_pico_flash_safely would let it read flash during a write */
  while(sc_pico_flash_is_core1_running() == false) tight_loop_contents();
  return 0;
}

void sc_thread_join(sc_thread* thread) { (void)thread; }
