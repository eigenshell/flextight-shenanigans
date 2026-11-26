/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The firmware's log: a ring of text in RAM that the host reads with the
 * wire's LOG op (sbtool.py log). Each sc_pico_log call adds one line,
 * stamped with the time since boot. printf (the CYW43 driver's
 * warnings, lwIP's asserts) lands in the same ring, unstamped. When the
 * host reads less often than the ring fills, the oldest text is lost
 * and the next read starts with a line that says so. */
#ifndef SC_PICO_LOG_H
#define SC_PICO_LOG_H

#include <stdint.h>

/* Once, first thing at boot: printf goes into the ring from now on. */
void sc_pico_log_init(void);

/* One line into the ring, printf-style; the newline is added. A line
 * longer than 160 bytes is cut. Safe anywhere but in an interrupt
 * handler that may run while the main loop logs (none does today). */
void sc_pico_log(const char* format, ...) __attribute__((format(printf, 1, 2)));

/* Copies text logged since the last read into out, at most capacity
 * bytes, and moves the read position past it.
 * Returns the bytes copied: 0 when there is nothing new. */
uint32_t sc_pico_log_read(uint8_t* out, uint32_t capacity);

#endif
