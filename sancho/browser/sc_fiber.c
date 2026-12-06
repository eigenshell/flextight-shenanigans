/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_fiber.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef SC_FIBER_STACK_BYTES
#define SC_FIBER_STACK_BYTES (256 * 1024)
#endif

#ifndef SC_FIBER_ASYNCIFY_BYTES
#define SC_FIBER_ASYNCIFY_BYTES (64 * 1024)
#endif

#define STACK_ALIGNMENT_BYTES 16
#define STACK_GUARD_WORDS 16
#define STACK_GUARD_WORD 0x5afe57acu

typedef struct asyncify_data {
  uint32_t current_address;
  uint32_t end_address;
} asyncify_data;

typedef struct fiber {
  bool is_used;
  sc_fiber_function* function;
  void* argument;
  uint32_t* stack;
  asyncify_data* asyncify;
} fiber;

uint32_t sc_fiber_read_stack_pointer(void);
void sc_fiber_write_stack_pointer(uint32_t stack_pointer);

__attribute__((import_module("sc_fiber"), import_name("suspend"))) void
sc_fiber_import_suspend(uint32_t deadline_ms);

__attribute__((import_module("sc_fiber"), import_name("wake_all"))) void
sc_fiber_import_wake_all(void);

__attribute__((import_module("sc_fiber"), import_name("now_ms"))) uint32_t
sc_fiber_import_now_ms(void);

__attribute__((import_module("sc_fiber"), import_name("started"))) void
sc_fiber_import_started(int32_t fiber, uint32_t asyncify_data_address);

static fiber g_fibers[SC_FIBER_COUNT_MAX];
static int32_t g_current = SC_FIBER_OUTSIDE;
static uint32_t g_outside_stack_pointer;

static void fail(const char* message) {
  fprintf(stderr, "sc_fiber: %s\n", message);
  abort();
}

static int32_t find_unused_fiber(void) {
  for(int32_t index = 0; index < SC_FIBER_COUNT_MAX; index++) {
    if(g_fibers[index].is_used == false) return index;
  }
  return -1;
}

static uint32_t find_top_of_stack(const fiber* owner) {
  uintptr_t end = (uintptr_t)owner->stack + SC_FIBER_STACK_BYTES;
  return (uint32_t)(end & ~(uintptr_t)(STACK_ALIGNMENT_BYTES - 1));
}

static void write_stack_guard(fiber* owner) {
  for(uint32_t word = 0; word < STACK_GUARD_WORDS; word++) {
    owner->stack[word] = STACK_GUARD_WORD;
  }
}

static void check_stack_guard(const fiber* owner) {
  for(uint32_t word = 0; word < STACK_GUARD_WORDS; word++) {
    if(owner->stack[word] != STACK_GUARD_WORD) {
      fail("a fiber overflowed its stack (raise SC_FIBER_STACK_BYTES)");
    }
  }
}

static void reset_asyncify_data(asyncify_data* data) {
  data->current_address = (uint32_t)(uintptr_t)(data + 1);
  data->end_address = data->current_address + SC_FIBER_ASYNCIFY_BYTES;
}

static void forget_fiber(fiber* owner) {
  free(owner->stack);
  free(owner->asyncify);
  owner->stack = NULL;
  owner->asyncify = NULL;
  owner->is_used = false;
}

int32_t sc_fiber_start(sc_fiber_function* function, void* argument) {
  int32_t index = find_unused_fiber();
  if(index < 0) return -1;
  fiber* started = &g_fibers[index];
  started->stack = malloc(SC_FIBER_STACK_BYTES);
  started->asyncify = malloc(sizeof(asyncify_data) + SC_FIBER_ASYNCIFY_BYTES);
  if(started->stack == NULL || started->asyncify == NULL) {
    forget_fiber(started);
    return -1;
  }
  started->is_used = true;
  started->function = function;
  started->argument = argument;
  write_stack_guard(started);
  reset_asyncify_data(started->asyncify);
  sc_fiber_import_started(index, (uint32_t)(uintptr_t)started->asyncify);
  return index;
}

__attribute__((export_name("sc_fiber_enter"))) void sc_fiber_enter(
  int32_t index) {
  if(index < 0 ||
     index >= SC_FIBER_COUNT_MAX ||
     g_fibers[index].is_used == false) {
    fail("entered a fiber that does not exist");
  }
  fiber* entered = &g_fibers[index];
  g_outside_stack_pointer = sc_fiber_read_stack_pointer();
  g_current = index;
  sc_fiber_write_stack_pointer(find_top_of_stack(entered));
  entered->function(entered->argument);
  check_stack_guard(entered);
  sc_fiber_write_stack_pointer(g_outside_stack_pointer);
  g_current = SC_FIBER_OUTSIDE;
  forget_fiber(entered);
  sc_fiber_wake_all();
}

void sc_fiber_wait_until(uint32_t deadline_ms) {
  int32_t self = g_current;
  if(self == SC_FIBER_OUTSIDE) fail("waited outside any fiber");
  fiber* waiting = &g_fibers[self];
  check_stack_guard(waiting);
  uint32_t own_stack_pointer = sc_fiber_read_stack_pointer();
  reset_asyncify_data(waiting->asyncify);
  sc_fiber_write_stack_pointer(g_outside_stack_pointer);
  g_current = SC_FIBER_OUTSIDE;
  sc_fiber_import_suspend(deadline_ms);
  g_outside_stack_pointer = sc_fiber_read_stack_pointer();
  sc_fiber_write_stack_pointer(own_stack_pointer);
  g_current = self;
}

void sc_fiber_wake_all(void) { sc_fiber_import_wake_all(); }

uint32_t sc_fiber_now_ms(void) { return sc_fiber_import_now_ms(); }

int32_t sc_fiber_current(void) { return g_current; }
