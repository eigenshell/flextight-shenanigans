/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_LOG_H
#define SC_PICO_LOG_H

#include <stdint.h>

void sc_pico_log_init(void);

void sc_pico_log(const char* format, ...) __attribute__((format(printf, 1, 2)));

uint32_t sc_pico_log_read(uint8_t* out, uint32_t capacity_bytes);

#endif
