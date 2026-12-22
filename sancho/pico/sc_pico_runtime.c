/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_runtime.h"

#include <hardware/sync.h>
#include <malloc.h>
#include <pico/cyw43_arch.h>
#include <pico/mutex.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#include "sc_pico_wifi.h"

#define UNUSED_STACK_WORD_PAINT 0x5ac0c0deu
#define AAPCS_STACK_ALIGNMENT_BYTES 8u

static uint32_t core0_stack[SC_PICO_CORE0_STACK_BYTES / sizeof(uint32_t)]
  __attribute__((aligned(AAPCS_STACK_ALIGNMENT_BYTES)));

static void (*function_on_core0_stack)(void);

static volatile bool is_woken;

extern char __HeapLimit;

auto_init_recursive_mutex(mallinfo_heap_walk_lock_the_sdk_leaves_empty);

struct _reent;

void __malloc_lock(struct _reent* reent) {
  (void)reent;
  recursive_mutex_enter_blocking(&mallinfo_heap_walk_lock_the_sdk_leaves_empty);
}

void __malloc_unlock(struct _reent* reent) {
  (void)reent;
  recursive_mutex_exit(&mallinfo_heap_walk_lock_the_sdk_leaves_empty);
}

static void paint(uint32_t* stack, size_t words) {
  for(size_t index = 0; index < words; index++)
    stack[index] = UNUSED_STACK_WORD_PAINT;
}

static size_t peak_used_bytes(const uint32_t* stack, size_t words) {
  size_t index = 0;
  while(index < words && stack[index] == UNUSED_STACK_WORD_PAINT) index++;
  return (words - index) * sizeof(uint32_t);
}

static void __attribute__((noreturn)) set_limit_before_stack_then_call(
  uint32_t* bottom_below_boot_stack_limit, uint32_t* top,
  void (*function_never_returning)(void)) {
  __asm volatile(
    "msr msplim, %[bottom]\n"
    "msr msp, %[top]\n"
    "isb\n"
    "blx %[function]\n"
    "1: b 1b\n"
    :
    : [bottom] "r"(bottom_below_boot_stack_limit), [top] "r"(top),
      [function] "r"(function_never_returning)
    : "memory");
  __builtin_unreachable();
}

static void paint_core1s_stack_once_the_boot_stack_in_it_is_left(void) {
  paint(sc_pico_core1_stack,
        sizeof sc_pico_core1_stack / sizeof sc_pico_core1_stack[0]);
  function_on_core0_stack();
}

void sc_pico_run_on_core0_stack(void (*function)(void)) {
  size_t words = sizeof core0_stack / sizeof core0_stack[0];
  paint(core0_stack, words);
  function_on_core0_stack = function;
  set_limit_before_stack_then_call(
    core0_stack, core0_stack + words,
    paint_core1s_stack_once_the_boot_stack_in_it_is_left);
}

static void do_nothing_the_wake_alone_ends_the_radio_wait(
  async_context_t* context, async_when_pending_worker_t* worker) {
  (void)context;
  (void)worker;
}

static async_when_pending_worker_t a_wake_ends_the_radio_wait = {
  .do_work = do_nothing_the_wake_alone_ends_the_radio_wait,
};

void sc_pico_runtime_wake_ends_the_radio_wait_too(void) {
  if(sc_pico_wifi_is_on() == false) return;
  async_context_add_when_pending_worker(cyw43_arch_async_context(),
                                        &a_wake_ends_the_radio_wait);
}

void sc_pico_runtime_wake(void* context) {
  (void)context;
  is_woken = true;
  __sev();
  if(sc_pico_wifi_is_on()) {
    async_context_set_work_pending(cyw43_arch_async_context(),
                                   &a_wake_ends_the_radio_wait);
  }
}

bool sc_pico_runtime_take_wake(void) {
  if(is_woken == false) return false;
  is_woken = false;
  return true;
}

size_t sc_pico_core0_stack_peak_bytes(void) {
  return peak_used_bytes(core0_stack,
                         sizeof core0_stack / sizeof core0_stack[0]);
}

size_t sc_pico_core1_stack_peak_bytes(void) {
  return peak_used_bytes(sc_pico_core1_stack, sizeof sc_pico_core1_stack /
                                                sizeof sc_pico_core1_stack[0]);
}

size_t sc_pico_heap_free_bytes(void) {
  struct mallinfo info = mallinfo();
  char* brk = sbrk(0);
  size_t bytes_not_yet_given_by_sbrk =
    brk != (char*)-1 && brk < &__HeapLimit ? (size_t)(&__HeapLimit - brk) : 0;
  return info.fordblks + bytes_not_yet_given_by_sbrk;
}
