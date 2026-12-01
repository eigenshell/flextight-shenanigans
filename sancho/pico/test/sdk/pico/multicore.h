/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_PICO_MULTICORE_H
#define SDK_FAKE_PICO_MULTICORE_H

#include <stddef.h>
#include <stdint.h>

void multicore_launch_core1_with_stack(void (*entry)(void), uint32_t* stack,
                                       size_t stack_bytes);

#endif
