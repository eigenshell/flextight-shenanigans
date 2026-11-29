/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server firmware's two cores (the Pico port, Part C). Core 0: the
 * loop (USB's log, the radio and lwIP, the HTTPS server, Sancho's API,
 * the watchdog's and the pump's ticks), never waiting. Core 1: the
 * queue's executor (sc_queue_start: sc_thread_pico.c), all SCSI, which
 * may block. Each runs on a stack of its own in main RAM (the 4 KB
 * scratch banks are too small for a TLS handshake or a scan). What core
 * 1 produces (events, records, the queue's changes) wakes core 0
 * (sc_pico_runtime_wake). */
#ifndef SC_PICO_RUNTIME_H
#define SC_PICO_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* core 0's stack: the loop's (mbedTLS's handshake, sc_api's handlers,
 * the snapshot's pieces) */
#define SC_PICO_CORE0_STACK_BYTES (24 * 1024)
/* core 1's stack: the executor's (the scan code, the upload) */
#define SC_PICO_CORE1_STACK_BYTES (16 * 1024)

/* Runs function on core 0's own stack (never returns). Once, from main,
 * before anything keeps a pointer into the boot stack. */
void sc_pico_run_on_core0_stack(void (*function)(void))
  __attribute__((noreturn));

/* The loop is woken (any core, never waits): its next turn comes at
 * once. sc_wake_function's form: context unused. */
void sc_pico_runtime_wake(void* context);

/* true once since the last call when something woke the loop */
bool sc_pico_runtime_take_wake(void);

/* The two stacks' most used bytes so far (painted at boot), and the
 * heap's free bytes (mbedTLS's sessions, the bodies). */
size_t sc_pico_core0_stack_used(void);
size_t sc_pico_core1_stack_used(void);
size_t sc_pico_heap_free(void);

/* core 1's stack's bottom (sc_thread_pico.c launches on it) */
extern uint32_t
  sc_pico_core1_stack[SC_PICO_CORE1_STACK_BYTES / sizeof(uint32_t)];

#endif
