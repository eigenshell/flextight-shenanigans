/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_STORE_H
#define SC_MICROCODE_STORE_H

#include <stdint.h>

#include "ft_microcode.h"
#include "sc_flash.h"

#define SC_MICROCODE_STORE_OFFSET 0x10000u
#define SC_MICROCODE_STORE_COPY_BYTES 0x11000u

typedef enum sc_microcode_saved {
  SC_MICROCODE_SAVED,
  SC_MICROCODE_SAVE_REFUSED,
  SC_MICROCODE_SAVE_FAILED
} sc_microcode_saved;

typedef enum sc_microcode_loaded {
  SC_MICROCODE_LOADED,
  SC_MICROCODE_NONE,
  SC_MICROCODE_REJECTED,
  SC_MICROCODE_LOAD_FAILED
} sc_microcode_loaded;

sc_microcode_saved sc_microcode_store_save(const sc_flash* flash,
                                           const uint8_t* image,
                                           uint32_t length,
                                           const ft_microcode_entry* known,
                                           uint32_t known_count,
                                           ft_microcode_match* match_out);

sc_microcode_loaded sc_microcode_store_load(
  const sc_flash* flash, uint8_t image_out_if_loaded[FT_MICROCODE_BYTES],
  const ft_microcode_entry* known, uint32_t known_count,
  ft_microcode_match* match_out);

int32_t sc_microcode_store_wipe(const sc_flash* flash);

#endif
