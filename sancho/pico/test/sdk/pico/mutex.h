/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_PICO_MUTEX_H
#define SDK_FAKE_PICO_MUTEX_H

#include <stdbool.h>

typedef struct mutex_t {
  bool is_owned;
} mutex_t;

void mutex_init(mutex_t* mutex);

void mutex_enter_blocking(mutex_t* mutex);

void mutex_exit(mutex_t* mutex);

#endif
