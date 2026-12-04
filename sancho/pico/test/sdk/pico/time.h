/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_PICO_TIME_H
#define SDK_FAKE_PICO_TIME_H

#include <stdbool.h>
#include <stdint.h>

typedef uint64_t absolute_time_t;

absolute_time_t make_timeout_time_ms(uint32_t ms);

bool best_effort_wfe_or_timeout(absolute_time_t deadline);

bool time_reached(absolute_time_t t);

void tight_loop_contents(void);

#endif
