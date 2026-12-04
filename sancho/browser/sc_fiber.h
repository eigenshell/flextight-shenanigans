/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_FIBER_H
#define SC_FIBER_H

#include <stdint.h>

#define SC_FIBER_UNTIL_WOKEN UINT32_MAX
#define SC_FIBER_OUTSIDE (-1)
#define SC_FIBER_COUNT_MAX 8

typedef void sc_fiber_function(void* argument);

int32_t sc_fiber_start(sc_fiber_function* function, void* argument);

void sc_fiber_wait_until(uint32_t deadline_ms);

void sc_fiber_wake_all(void);

uint32_t sc_fiber_now_ms(void);

int32_t sc_fiber_current(void);

#endif
