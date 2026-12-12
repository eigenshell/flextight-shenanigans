/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_PICO_TIME_H
#define SDK_FAKE_PICO_TIME_H

#include <stdbool.h>
#include <stdint.h>

typedef uint64_t absolute_time_t;

absolute_time_t make_timeout_time_ms(uint32_t ms);

absolute_time_t get_absolute_time(void);

uint32_t to_ms_since_boot(absolute_time_t t);

uint64_t to_us_since_boot(absolute_time_t t);

bool best_effort_wfe_or_timeout(absolute_time_t deadline);

bool time_reached(absolute_time_t t);

void tight_loop_contents(void);

#endif
