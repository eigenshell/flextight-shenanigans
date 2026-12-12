/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_RUNTIME_H
#define SC_PICO_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SC_PICO_CORE0_STACK_BYTES (24 * 1024)
#define SC_PICO_CORE1_STACK_BYTES (16 * 1024)

void sc_pico_run_on_core0_stack(void (*function)(void))
  __attribute__((noreturn));

void sc_pico_runtime_wake(void* context);

void sc_pico_runtime_wake_ends_the_radio_wait_too(void);

bool sc_pico_runtime_take_wake(void);

size_t sc_pico_core0_stack_peak_bytes(void);
size_t sc_pico_core1_stack_peak_bytes(void);
size_t sc_pico_heap_free_bytes(void);

extern uint32_t
  sc_pico_core1_stack[SC_PICO_CORE1_STACK_BYTES / sizeof(uint32_t)];

#endif
