/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "sc_fiber.h"
#include "sc_thread.h"

#define LONGEST_TIMEOUT_MS 0x7fffffffu

static void fail(const sc_lock* lock, const char* what) {
  const char* name = lock->name != NULL ? lock->name : "an unnamed lock";
  fprintf(stderr, "sc_lock: %s %s (fiber %d holds it, fiber %d asked)\n", name,
          what, (int)lock->holder_fiber, (int)sc_fiber_current());
  abort();
}

#ifdef SC_LOCK_CHECKS
#define HELD_LOCKS_MAX 4
#define CONTEXT_COUNT (SC_FIBER_COUNT_MAX + 1)

typedef struct held_locks {
  const sc_lock* locks[HELD_LOCKS_MAX];
  uint32_t count;
} held_locks;

static void print_both_names_and_abort(const char* held_name,
                                       const char* taken_name) {
  fprintf(stderr, "sc_lock: %s taken while %s is held\n", taken_name,
          held_name);
  abort();
}

static sc_lock_failure_function* g_failure = print_both_names_and_abort;
static held_locks g_held[CONTEXT_COUNT];

sc_lock_failure_function* sc_lock_set_failure(
  sc_lock_failure_function* failure) {
  sc_lock_failure_function* previous = g_failure;
  g_failure = failure;
  return previous;
}

static held_locks* find_held_locks_of_current_fiber(void) {
  return &g_held[sc_fiber_current() + 1];
}

static bool may_take_while_held(const held_locks* held, const sc_lock* taken) {
  if(held->count == 0) return true;
  return held->count == 1 &&
         held->locks[0]->nesting == SC_LOCK_SCANNER &&
         taken->nesting == SC_LOCK_MAY_NEST_UNDER_SCANNER;
}

static void note_taken(const sc_lock* lock) {
  held_locks* held = find_held_locks_of_current_fiber();
  if(may_take_while_held(held, lock) == false) {
    g_failure(held->locks[held->count - 1]->name, lock->name);
  }
  if(held->count < HELD_LOCKS_MAX) held->locks[held->count++] = lock;
}

static void note_given(const sc_lock* lock) {
  held_locks* held = find_held_locks_of_current_fiber();
  for(uint32_t i = held->count; i > 0; i--) {
    if(held->locks[i - 1] != lock) continue;
    for(uint32_t after = i; after < held->count; after++) {
      held->locks[after - 1] = held->locks[after];
    }
    held->count--;
    return;
  }
}
#else
static void note_taken(const sc_lock* lock) { (void)lock; }

static void note_given(const sc_lock* lock) { (void)lock; }
#endif

static bool must_wait_for(const sc_lock* lock, int32_t self,
                          bool is_already_waiting) {
  if(lock->is_held) return true;
  if(self == SC_FIBER_OUTSIDE || is_already_waiting) return false;
  return lock->waiting_count > 0;
}

static void take_without_checks(sc_lock* lock) {
  int32_t self = sc_fiber_current();
  bool is_waiting = false;
  while(must_wait_for(lock, self, is_waiting)) {
    if(lock->is_held && lock->holder_fiber == self) {
      fail(lock, "taken again by its holder");
    }
    if(self == SC_FIBER_OUTSIDE) fail(lock, "taken outside any fiber");
    if(is_waiting == false) lock->waiting_count++;
    is_waiting = true;
    sc_fiber_wait_until(SC_FIBER_UNTIL_WOKEN);
  }
  if(is_waiting) lock->waiting_count--;
  lock->is_held = true;
  lock->holder_fiber = self;
}

static void give_without_checks(sc_lock* lock) {
  if(lock->is_held == false) fail(lock, "given while nobody holds it");
  if(lock->holder_fiber != sc_fiber_current()) {
    fail(lock, "given by a fiber that does not hold it");
  }
  lock->is_held = false;
  lock->holder_fiber = SC_FIBER_OUTSIDE;
  if(lock->waiting_count > 0) sc_fiber_wake_all();
}

static uint32_t find_deadline_ms(uint32_t timeout_ms) {
  if(timeout_ms > LONGEST_TIMEOUT_MS) return SC_FIBER_UNTIL_WOKEN;
  uint32_t deadline_ms = sc_fiber_now_ms() + timeout_ms;
  if(deadline_ms == SC_FIBER_UNTIL_WOKEN) deadline_ms--;
  return deadline_ms;
}

static bool is_before(uint32_t deadline_ms) {
  if(deadline_ms == SC_FIBER_UNTIL_WOKEN) return true;
  return (int32_t)(deadline_ms - sc_fiber_now_ms()) > 0;
}

void sc_lock_init(sc_lock* lock, const char* name, sc_lock_nesting nesting) {
  lock->name = name;
  lock->nesting = nesting;
  lock->is_held = false;
  lock->holder_fiber = SC_FIBER_OUTSIDE;
  lock->waiting_count = 0;
  lock->wake_count = 0;
}

void sc_lock_destroy(sc_lock* lock) {
  if(lock->is_held) fail(lock, "destroyed while held");
  if(lock->waiting_count > 0) fail(lock, "destroyed while a fiber waits");
  lock->name = NULL;
}

void sc_lock_take(sc_lock* lock) {
  note_taken(lock);
  take_without_checks(lock);
}

void sc_lock_give(sc_lock* lock) {
  note_given(lock);
  give_without_checks(lock);
}

void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms) {
  if(sc_fiber_current() == SC_FIBER_OUTSIDE) {
    fail(lock, "waited on outside any fiber");
  }
  uint32_t deadline_ms = find_deadline_ms(timeout_ms);
  uint32_t seen_wake_count = lock->wake_count;
  give_without_checks(lock);
  while(lock->wake_count == seen_wake_count && is_before(deadline_ms)) {
    sc_fiber_wait_until(deadline_ms);
  }
  take_without_checks(lock);
}

void sc_lock_wake(sc_lock* lock) {
  lock->wake_count++;
  sc_fiber_wake_all();
}

static void run_thread(void* context) {
  sc_thread* thread = context;
  thread->function(thread->argument);
  thread->is_finished = true;
}

int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument) {
  thread->function = function;
  thread->argument = argument;
  thread->is_finished = false;
  thread->fiber = sc_fiber_start(run_thread, thread);
  if(thread->fiber < 0) {
    thread->is_finished = true;
    return -1;
  }
  return 0;
}

void sc_thread_join(sc_thread* thread) {
  while(thread->is_finished == false) {
    if(sc_fiber_current() == SC_FIBER_OUTSIDE) {
      fprintf(stderr, "sc_thread: joined outside any fiber before the end\n");
      abort();
    }
    sc_fiber_wait_until(SC_FIBER_UNTIL_WOKEN);
  }
}
