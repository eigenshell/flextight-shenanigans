/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FLASH_RAM_H
#define FLASH_RAM_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_flash.h"

#define FLASH_RAM_BYTES (256 * 1024)
#define FLASH_RAM_SECTOR 4096
#define FLASH_RAM_PAGE 256
#define FLASH_RAM_NO_CUT (-1)
#define FLASH_RAM_NO_GLITCH (-1)
#define FLASH_RAM_ERASED_BEFORE_CUT_BYTES (FLASH_RAM_SECTOR / 2)

typedef struct flash_ram {
  uint8_t bytes[FLASH_RAM_BYTES];
  int32_t programs_before_cut_or_no_cut;
  int32_t erases_before_cut_or_no_cut;
  bool is_cut;
  bool is_read_failing;
  int32_t reads_before_glitch_or_no_glitch;
  uint32_t read_bytes;
  bool has_overprogram;
  uint32_t program_calls;
  uint32_t erase_calls;
} flash_ram;

static inline uint32_t flash_ram_first_half_landing_bytes(uint32_t length) {
  return length / 2;
}

static inline uint8_t nor_program_clears_bits_only(uint8_t old_byte,
                                                   uint8_t new_byte) {
  return old_byte & new_byte;
}

static inline int32_t flash_ram_read(void* ctx, uint32_t offset, void* out,
                                     uint32_t length) {
  flash_ram* ram = ctx;
  if(ram->is_read_failing || ram->is_cut) return -1;
  if(offset > FLASH_RAM_BYTES || FLASH_RAM_BYTES - offset < length) return -1;
  memcpy(out, ram->bytes + offset, length);
  ram->read_bytes += length;
  uint8_t* landed = out;
  if(ram->reads_before_glitch_or_no_glitch == 0 && length > 0) landed[0] ^= 1;
  if(ram->reads_before_glitch_or_no_glitch >= 0)
    ram->reads_before_glitch_or_no_glitch--;
  return 0;
}

static inline int32_t flash_ram_erase(void* ctx, uint32_t offset,
                                      uint32_t length) {
  flash_ram* ram = ctx;
  if(ram->is_cut) return -1;
  if(offset % FLASH_RAM_SECTOR != 0 || length % FLASH_RAM_SECTOR != 0)
    return -1;
  if(offset > FLASH_RAM_BYTES || FLASH_RAM_BYTES - offset < length) return -1;
  ram->erase_calls++;
  if(ram->erases_before_cut_or_no_cut == 0) {
    memset(ram->bytes + offset, 0xFF, FLASH_RAM_ERASED_BEFORE_CUT_BYTES);
    ram->is_cut = true;
    return -1;
  }
  if(ram->erases_before_cut_or_no_cut > 0) ram->erases_before_cut_or_no_cut--;
  memset(ram->bytes + offset, 0xFF, length);
  return 0;
}

static inline int32_t flash_ram_program(void* ctx, uint32_t offset,
                                        const void* data, uint32_t length) {
  flash_ram* ram = ctx;
  const uint8_t* bytes = data;
  if(ram->is_cut) return -1;
  if(offset % FLASH_RAM_PAGE != 0 || length % FLASH_RAM_PAGE != 0) return -1;
  if(offset > FLASH_RAM_BYTES || FLASH_RAM_BYTES - offset < length) return -1;
  ram->program_calls++;
  uint32_t landing = length;
  if(ram->programs_before_cut_or_no_cut == 0) {
    landing = flash_ram_first_half_landing_bytes(length);
    ram->is_cut = true;
  }
  if(ram->programs_before_cut_or_no_cut > 0)
    ram->programs_before_cut_or_no_cut--;
  for(uint32_t i = 0; i < landing; i++) {
    if(ram->bytes[offset + i] != 0xFF) ram->has_overprogram = true;
    ram->bytes[offset + i] =
      nor_program_clears_bits_only(ram->bytes[offset + i], bytes[i]);
  }
  if(ram->is_cut) return -1;
  return 0;
}

static inline void flash_ram_init(flash_ram* ram, sc_flash* flash_view_out) {
  memset(ram, 0, sizeof *ram);
  memset(ram->bytes, 0xFF, sizeof ram->bytes);
  ram->programs_before_cut_or_no_cut = FLASH_RAM_NO_CUT;
  ram->erases_before_cut_or_no_cut = FLASH_RAM_NO_CUT;
  ram->reads_before_glitch_or_no_glitch = FLASH_RAM_NO_GLITCH;
  flash_view_out->read = flash_ram_read;
  flash_view_out->erase = flash_ram_erase;
  flash_view_out->program = flash_ram_program;
  flash_view_out->ctx = ram;
  flash_view_out->sector_multiple_region_bytes = FLASH_RAM_BYTES;
  flash_view_out->sector_bytes = FLASH_RAM_SECTOR;
  flash_view_out->page_bytes = FLASH_RAM_PAGE;
}

static inline void flash_ram_reboot(flash_ram* ram) {
  ram->is_cut = false;
  ram->programs_before_cut_or_no_cut = FLASH_RAM_NO_CUT;
  ram->erases_before_cut_or_no_cut = FLASH_RAM_NO_CUT;
}

#endif
