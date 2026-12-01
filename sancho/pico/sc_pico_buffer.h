/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_BUFFER_H
#define SC_PICO_BUFFER_H

#include <stdbool.h>
#include <stdint.h>

#define SC_PICO_BUFFER_BYTES 65536u
#define SC_PICO_BUFFER_ALIGNMENT_FOR_WORD_ACCESS 4

typedef enum sc_pico_buffer_owner {
  SC_PICO_BUFFER_FREE,
  SC_PICO_BUFFER_BRIDGE_REQUEST,
  SC_PICO_BUFFER_MICROCODE_BOOT_READ,
  SC_PICO_BUFFER_MICROCODE_POST,
  SC_PICO_BUFFER_MICROCODE_UPLOAD
} sc_pico_buffer_owner;

uint8_t* sc_pico_buffer_claim(sc_pico_buffer_owner owner);

bool sc_pico_buffer_release(sc_pico_buffer_owner owner);

sc_pico_buffer_owner sc_pico_buffer_owner_of(void);

#endif
