/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_buffer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static uint8_t bytes_one_way_per_command[SC_PICO_BUFFER_BYTES]
  __attribute__((aligned(SC_PICO_BUFFER_ALIGNMENT_FOR_WORD_ACCESS)));
static uint8_t owner_number = SC_PICO_BUFFER_FREE;

_Static_assert(SC_PICO_BUFFER_MICROCODE_UPLOAD <= UINT8_MAX,
               "every owner fits the owner byte");

uint8_t* sc_pico_buffer_claim(sc_pico_buffer_owner owner) {
  if(owner == SC_PICO_BUFFER_FREE) return NULL;
  if(owner_number != SC_PICO_BUFFER_FREE) return NULL;
  owner_number = (uint8_t)owner;
  return bytes_one_way_per_command;
}

bool sc_pico_buffer_release(sc_pico_buffer_owner owner) {
  if(owner == SC_PICO_BUFFER_FREE) return false;
  if(owner_number != (uint8_t)owner) return false;
  owner_number = SC_PICO_BUFFER_FREE;
  return true;
}

sc_pico_buffer_owner sc_pico_buffer_owner_of(void) {
  return (sc_pico_buffer_owner)owner_number;
}
