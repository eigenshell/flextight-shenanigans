/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A RAM flash for the setup tests (sc_flash.h), the size of the Pico's
 * data partition (plan S2), that keeps NOR flash's rules: erase sets
 * whole sectors to 0xFF, program can only clear bits, so programming a
 * byte that was not erased is caught (has_overprogram). A power cut can
 * be set: after so many more programs (or erases) the call in flight
 * lands half and fails, and every later one fails until the test
 * "reboots" (flash_ram_reboot). */
#ifndef FLASH_RAM_H
#define FLASH_RAM_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_flash.h"

/* the data partition: 0x3C0000..0x400000 */
#define FLASH_RAM_BYTES (256 * 1024)
#define FLASH_RAM_SECTOR 4096
#define FLASH_RAM_PAGE 256
/* "no power cut set" */
#define FLASH_RAM_NO_CUT (-1)

typedef struct flash_ram {
  /* the flash's bytes */
  uint8_t bytes[FLASH_RAM_BYTES];
  /* programs (erases) that still go through before the cut;
   * FLASH_RAM_NO_CUT: no cut */
  int32_t programs_left;
  int32_t erases_left;
  /* true once the power is cut: every call fails */
  bool is_cut;
  /* true: every read fails */
  bool is_read_failing;
  /* true once a program hit a byte that was not erased */
  bool has_overprogram;
  /* calls so far */
  uint32_t programs;
  uint32_t erases;
} flash_ram;

static inline int32_t flash_ram_read(void* ctx, uint32_t offset, void* out,
                                     uint32_t length) {
  flash_ram* ram = ctx;
  if(ram->is_read_failing || ram->is_cut) return -1;
  if(offset > FLASH_RAM_BYTES || FLASH_RAM_BYTES - offset < length) return -1;
  memcpy(out, ram->bytes + offset, length);
  return 0;
}

static inline int32_t flash_ram_erase(void* ctx, uint32_t offset,
                                      uint32_t length) {
  flash_ram* ram = ctx;
  if(ram->is_cut) return -1;
  if(offset % FLASH_RAM_SECTOR != 0 || length % FLASH_RAM_SECTOR != 0)
    return -1;
  if(offset > FLASH_RAM_BYTES || FLASH_RAM_BYTES - offset < length) return -1;
  ram->erases++;
  if(ram->erases_left == 0) {
    /* the cut mid-erase: half of the first sector is erased */
    memset(ram->bytes + offset, 0xFF, FLASH_RAM_SECTOR / 2);
    ram->is_cut = true;
    return -1;
  }
  if(ram->erases_left > 0) ram->erases_left--;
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
  ram->programs++;
  uint32_t landing = length;
  if(ram->programs_left == 0) {
    /* the cut mid-program: the first half of the page lands */
    landing = length / 2;
    ram->is_cut = true;
  }
  if(ram->programs_left > 0) ram->programs_left--;
  for(uint32_t i = 0; i < landing; i++) {
    if(ram->bytes[offset + i] != 0xFF) ram->has_overprogram = true;
    /* NOR: programming only clears bits */
    ram->bytes[offset + i] &= bytes[i];
  }
  if(ram->is_cut) return -1;
  return 0;
}

/* ram erased (all 0xFF), no cut; flash the sc_flash view of it */
static inline void flash_ram_init(flash_ram* ram, sc_flash* flash) {
  memset(ram, 0, sizeof *ram);
  memset(ram->bytes, 0xFF, sizeof ram->bytes);
  ram->programs_left = FLASH_RAM_NO_CUT;
  ram->erases_left = FLASH_RAM_NO_CUT;
  flash->read = flash_ram_read;
  flash->erase = flash_ram_erase;
  flash->program = flash_ram_program;
  flash->ctx = ram;
  flash->size = FLASH_RAM_BYTES;
  flash->sector_bytes = FLASH_RAM_SECTOR;
  flash->page_bytes = FLASH_RAM_PAGE;
}

/* power back: the cut is over, none set */
static inline void flash_ram_reboot(flash_ram* ram) {
  ram->is_cut = false;
  ram->programs_left = FLASH_RAM_NO_CUT;
  ram->erases_left = FLASH_RAM_NO_CUT;
}

#endif
