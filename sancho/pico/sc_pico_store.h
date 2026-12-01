/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_STORE_H
#define SC_PICO_STORE_H

#include <stddef.h>
#include <stdint.h>

int32_t sc_pico_store_open(void);

const uint8_t* sc_pico_store_find(const char* name, uint32_t* length_bytes);

int32_t sc_pico_store_write_pausing_core1(const char* name,
                                          const uint8_t* bytes, size_t length);

uint32_t sc_pico_store_capacity_bytes(const char* name);

#endif
