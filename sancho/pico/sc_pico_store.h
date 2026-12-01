/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_STORE_H
#define SC_PICO_STORE_H

#include <stddef.h>
#include <stdint.h>

int32_t sc_pico_store_open(void);

const uint8_t* sc_pico_store_find(const char* name, uint32_t* length_bytes);

/* Writes erase and program with core 1 paused (sc_pico_flash.c): call them
 * from core 0's loop, never from the executor. */
int32_t sc_pico_store_write(const char* name, const uint8_t* bytes,
                            size_t length);

uint32_t sc_pico_store_capacity_bytes(const char* name);

#endif
