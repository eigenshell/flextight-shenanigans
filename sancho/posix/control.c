/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "control.h"

#include <stdint.h>
#include <time.h>

#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000

uint32_t control_now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  uint64_t monotonic_ms =
    (uint64_t)now.tv_sec * MS_PER_SECOND + (uint64_t)now.tv_nsec / NS_PER_MS;
  uint32_t ms_wrapping_at_2_to_the_32 = (uint32_t)monotonic_ms;
  return ms_wrapping_at_2_to_the_32;
}

uint32_t control_clock(void* unused_context) {
  (void)unused_context;
  return control_now_ms();
}
