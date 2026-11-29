/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_runtime.h */
#include "sc_pico_runtime.h"

#include <hardware/sync.h>
#include <malloc.h>
#include <pico/mutex.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

/* what an unused stack word holds (painted at boot) */
#define STACK_PAINT 0x5ac0c0deu
/* a stack's top keeps 8-byte alignment (AAPCS) */
#define STACK_ALIGNMENT 8u

static uint32_t core0_stack[SC_PICO_CORE0_STACK_BYTES / sizeof(uint32_t)]
  __attribute__((aligned(STACK_ALIGNMENT)));
uint32_t sc_pico_core1_stack[SC_PICO_CORE1_STACK_BYTES / sizeof(uint32_t)]
  __attribute__((aligned(STACK_ALIGNMENT)));

static volatile bool is_woken;

/* the linker's end of the heap (memmap_default.ld) */
extern char __HeapLimit;

/* newlib's heap lock, which the SDK leaves empty: pico_malloc guards
 * malloc and free with its own mutex, but not mallinfo (the status
 * line), which walks the free lists while core 1 may allocate. newlib
 * takes it around every heap walk, nested (recursive). */
auto_init_recursive_mutex(heap_lock);

struct _reent;

void __malloc_lock(struct _reent* reent) {
  (void)reent;
  recursive_mutex_enter_blocking(&heap_lock);
}

void __malloc_unlock(struct _reent* reent) {
  (void)reent;
  recursive_mutex_exit(&heap_lock);
}

static void paint(uint32_t* stack, size_t words) {
  for(size_t index = 0; index < words; index++) stack[index] = STACK_PAINT;
}

/* the bytes from the deepest word ever written to the top */
static size_t used(const uint32_t* stack, size_t words) {
  size_t index = 0;
  while(index < words && stack[index] == STACK_PAINT) index++;
  return (words - index) * sizeof(uint32_t);
}

void sc_pico_run_on_core0_stack(void (*function)(void)) {
  size_t words = sizeof core0_stack / sizeof core0_stack[0];
  paint(core0_stack, words);
  paint(sc_pico_core1_stack,
        sizeof sc_pico_core1_stack / sizeof sc_pico_core1_stack[0]);
  uint32_t* bottom = core0_stack;
  uint32_t* top = core0_stack + words;
  /* the stack limit first (the new stack lies below the boot stack's
   * old limit), then the stack itself; interrupts use it too (one
   * stack, MSP). function never returns: nothing of the boot stack is
   * used again. */
  __asm volatile(
    "msr msplim, %[bottom]\n"
    "msr msp, %[top]\n"
    "isb\n"
    "blx %[function]\n"
    "1: b 1b\n"
    :
    : [bottom] "r"(bottom), [top] "r"(top), [function] "r"(function)
    : "memory");
  __builtin_unreachable();
}

void sc_pico_runtime_wake(void* context) {
  (void)context;
  is_woken = true;
  /* the loop may sleep in a wfe (cyw43_arch_wait_for_work_until) */
  __sev();
}

bool sc_pico_runtime_take_wake(void) {
  if(is_woken == false) return false;
  is_woken = false;
  return true;
}

size_t sc_pico_core0_stack_used(void) {
  return used(core0_stack, sizeof core0_stack / sizeof core0_stack[0]);
}

size_t sc_pico_core1_stack_used(void) {
  return used(sc_pico_core1_stack,
              sizeof sc_pico_core1_stack / sizeof sc_pico_core1_stack[0]);
}

size_t sc_pico_heap_free(void) {
  struct mallinfo info = mallinfo();
  /* free inside the arena, and what sbrk has not handed out yet */
  char* brk = sbrk(0);
  size_t untouched =
    brk != (char*)-1 && brk < &__HeapLimit ? (size_t)(&__HeapLimit - brk) : 0;
  /* safe: fordblks counts bytes, never negative */
  return (size_t)info.fordblks + untouched;
}
