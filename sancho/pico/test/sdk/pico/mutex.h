/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_PICO_MUTEX_H
#define SDK_FAKE_PICO_MUTEX_H

#include <stdbool.h>
#include <stdint.h>

typedef struct mutex_t {
  bool is_owned;
} mutex_t;

void mutex_init(mutex_t* mutex);

bool mutex_try_enter(mutex_t* mutex, uint32_t* owner_out);

void mutex_exit(mutex_t* mutex);

#endif
