/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_fiber.h"
#include "sc_thread.h"

#define TIMEOUT_MS 120
#define LATE_MS 1000
#define SIGNAL_TIMEOUT_MS 10000
#define SIGNAL_DELAY_MS 40
#define HOST_TIMEOUT_MS 8000
#define RECURSION_DEPTH 24
#define SCRIBBLE_DEPTH (RECURSION_DEPTH * 4)
#define FRAME_BYTES 512

typedef struct fiber_role {
  const char* name;
  uint8_t pattern;
  int32_t fiber;
} fiber_role;

static sc_lock g_scanner;
static sc_lock g_data_ring;
static sc_lock g_signal;
static sc_lock g_host;
static sc_thread g_holder;
static sc_thread g_contender;
static fiber_role g_holder_role = {"holder", 0x11, -1};
static fiber_role g_contender_role = {"contender", 0x77, -1};
static uint32_t g_checks;
static uint32_t g_failures;
static bool g_is_done;
static sc_atomic_flag g_holder_has_scanner;
static bool g_holder_gave_scanner;
static bool g_contender_waits_for_signal;
static bool g_signal_sent;
static int32_t g_host_waiters;
static bool g_is_host_poked;
static uint8_t* volatile g_deepest_frame;
static uint32_t g_nesting_failures;

static void check(bool is_true, const char* what) {
  g_checks++;
  if(is_true == false) g_failures++;
  printf("%s %s\n", is_true ? "ok" : "not ok", what);
}

static uint32_t elapsed_ms(uint32_t since_ms) {
  return sc_fiber_now_ms() - since_ms;
}

static void sleep_ms(uint32_t duration_ms) {
  uint32_t deadline_ms = sc_fiber_now_ms() + duration_ms;
  while((int32_t)(deadline_ms - sc_fiber_now_ms()) > 0) {
    sc_fiber_wait_until(deadline_ms);
  }
}

static void wait_for_host_poke(void) {
  sc_lock_take(&g_host);
  g_host_waiters++;
  uint32_t started_ms = sc_fiber_now_ms();
  while(g_is_host_poked == false && elapsed_ms(started_ms) < HOST_TIMEOUT_MS) {
    sc_lock_wait(&g_host, HOST_TIMEOUT_MS - elapsed_ms(started_ms));
  }
  g_host_waiters--;
  sc_lock_give(&g_host);
}

static bool wait_deep_in_the_stack(const fiber_role* role, uint32_t depth) {
  uint8_t frame[FRAME_BYTES];
  memset(frame, (int)(role->pattern + depth), sizeof frame);
  g_deepest_frame = frame;
  bool is_intact = true;
  if(depth == 0) {
    wait_for_host_poke();
  } else {
    is_intact = wait_deep_in_the_stack(role, depth - 1);
  }
  for(uint32_t i = 0; i < sizeof frame; i++) {
    if(frame[i] != (uint8_t)(role->pattern + depth)) is_intact = false;
  }
  return is_intact;
}

static void scribble_deep_in_the_stack(uint32_t depth) {
  uint8_t frame[FRAME_BYTES];
  memset(frame, 0xee, sizeof frame);
  g_deepest_frame = frame;
  if(depth > 0) scribble_deep_in_the_stack(depth - 1);
}

static void run_holder(void* argument) {
  fiber_role* role = argument;
  role->fiber = sc_fiber_current();
  sc_lock_take(&g_scanner);
  sc_atomic_flag_set(&g_holder_has_scanner);
  sc_lock_take(&g_data_ring);
  uint32_t started_ms = sc_fiber_now_ms();
  sc_lock_wait(&g_data_ring, TIMEOUT_MS);
  uint32_t waited_ms = elapsed_ms(started_ms);
  printf("holder waited %u ms for a %u ms timeout\n", (unsigned)waited_ms,
         (unsigned)TIMEOUT_MS);
  check(waited_ms >= TIMEOUT_MS && waited_ms < TIMEOUT_MS + LATE_MS,
        "sc_lock_wait times out on real time");
  sc_lock_give(&g_data_ring);
  g_holder_gave_scanner = true;
  sc_lock_give(&g_scanner);

  while(g_contender_waits_for_signal == false) sleep_ms(1);
  sleep_ms(SIGNAL_DELAY_MS);
  sc_lock_take(&g_signal);
  g_signal_sent = true;
  sc_lock_wake(&g_signal);
  sc_lock_give(&g_signal);

  check(wait_deep_in_the_stack(role, RECURSION_DEPTH),
        "the holder's stack frames survive the other fiber's");
  scribble_deep_in_the_stack(SCRIBBLE_DEPTH);
}

static void run_contender(void* argument) {
  fiber_role* role = argument;
  role->fiber = sc_fiber_current();
  while(sc_atomic_flag_is_set(&g_holder_has_scanner) == false) sleep_ms(1);
  uint32_t started_ms = sc_fiber_now_ms();
  sc_lock_take(&g_scanner);
  uint32_t blocked_ms = elapsed_ms(started_ms);
  check(g_holder_gave_scanner,
        "the contender gets the scanner lock only after the holder gave it");
  check(blocked_ms + LATE_MS / 10 >= TIMEOUT_MS,
        "the contender blocked while the holder waited on the data ring");
  sc_lock_give(&g_scanner);

  sc_lock_take(&g_signal);
  g_contender_waits_for_signal = true;
  started_ms = sc_fiber_now_ms();
  while(g_signal_sent == false && elapsed_ms(started_ms) < SIGNAL_TIMEOUT_MS) {
    sc_lock_wait(&g_signal, SIGNAL_TIMEOUT_MS);
  }
  uint32_t waited_ms = elapsed_ms(started_ms);
  sc_lock_give(&g_signal);
  printf("contender woken after %u ms of a %u ms wait\n", (unsigned)waited_ms,
         (unsigned)SIGNAL_TIMEOUT_MS);
  check(g_signal_sent && waited_ms >= SIGNAL_DELAY_MS && waited_ms < LATE_MS,
        "sc_lock_wake ends sc_lock_wait early");

  check(wait_deep_in_the_stack(role, RECURSION_DEPTH),
        "the contender's stack frames survive the other fiber's");
  scribble_deep_in_the_stack(SCRIBBLE_DEPTH);
}

static void note_nesting_failure(const char* held_name,
                                 const char* taken_name) {
  printf("nesting failure noted: %s under %s\n", taken_name, held_name);
  g_nesting_failures++;
}

static void check_lock_nesting(void) {
  sc_lock alone;
  sc_lock_init(&alone, "alone", SC_LOCK_HELD_ALONE);
  sc_lock_failure_function* previous =
    sc_lock_set_failure(note_nesting_failure);
  sc_lock_take(&g_scanner);
  sc_lock_take(&g_data_ring);
  sc_lock_give(&g_data_ring);
  sc_lock_give(&g_scanner);
  check(g_nesting_failures == 0, "the data ring may nest under the scanner");
  sc_lock_take(&alone);
  sc_lock_take(&g_data_ring);
  sc_lock_give(&g_data_ring);
  sc_lock_give(&alone);
  check(g_nesting_failures == 1, "a lock held alone may not have another");
  sc_lock_set_failure(previous);
  sc_lock_destroy(&alone);
}

static void run_main(void* argument) {
  (void)argument;
  int32_t self = sc_fiber_current();
  check(self >= 0, "the main fiber knows its number");
  check_lock_nesting();
  check(sc_thread_start(&g_holder, run_holder, &g_holder_role) == 0,
        "the holder starts");
  check(sc_thread_start(&g_contender, run_contender, &g_contender_role) == 0,
        "the contender starts");
  check(g_holder_role.fiber == -1, "sc_thread_start does not run it inline");
  sc_thread_join(&g_holder);
  sc_thread_join(&g_contender);
  check(g_holder.is_finished && g_contender.is_finished,
        "sc_thread_join returns once both fibers finished");
  check(g_holder_role.fiber >= 0 &&
          g_contender_role.fiber >= 0 &&
          g_holder_role.fiber != g_contender_role.fiber &&
          g_holder_role.fiber != self,
        "each fiber has its own number");
  check(sc_fiber_current() == self, "the main fiber is current again");
  printf("done: %u checks, %u failed\n", (unsigned)g_checks,
         (unsigned)g_failures);
  g_is_done = true;
}

__attribute__((export_name("test_fibers_start"))) int32_t
test_fibers_start(void) {
  sc_lock_init(&g_scanner, "scanner", SC_LOCK_SCANNER);
  sc_lock_init(&g_data_ring, "data ring", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  sc_lock_init(&g_signal, "signal", SC_LOCK_HELD_ALONE);
  sc_lock_init(&g_host, "host", SC_LOCK_HELD_ALONE);
  check(sc_fiber_current() == SC_FIBER_OUTSIDE,
        "an export runs outside any fiber");
  return sc_fiber_start(run_main, NULL);
}

__attribute__((export_name("test_fibers_host_waiters"))) int32_t
test_fibers_host_waiters(void) {
  return g_host_waiters;
}

__attribute__((export_name("test_fibers_poke"))) int32_t
test_fibers_poke(void) {
  int32_t current = sc_fiber_current();
  sc_lock_take(&g_host);
  g_is_host_poked = true;
  sc_lock_wake(&g_host);
  sc_lock_give(&g_host);
  return current;
}

__attribute__((export_name("test_fibers_result"))) int32_t
test_fibers_result(void) {
  if(g_is_done == false) return -1;
  return (int32_t)g_failures;
}

static void hold_scanner_forever(void* argument) {
  (void)argument;
  sc_lock_take(&g_scanner);
  sc_lock_take(&g_data_ring);
  for(;;) sc_lock_wait(&g_data_ring, SC_FIBER_UNTIL_WOKEN);
}

__attribute__((export_name("test_fibers_hold_scanner"))) int32_t
test_fibers_hold_scanner(void) {
  sc_lock_init(&g_scanner, "scanner", SC_LOCK_SCANNER);
  sc_lock_init(&g_data_ring, "data ring", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  return sc_fiber_start(hold_scanner_forever, NULL);
}

__attribute__((export_name("test_fibers_take_scanner_outside"))) void
test_fibers_take_scanner_outside(void) {
  sc_lock_take(&g_scanner);
}
