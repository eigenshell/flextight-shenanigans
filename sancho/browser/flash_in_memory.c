/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "flash_in_memory.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sc_flash.h"

#define ERASED_BYTE 0xFF

static bool is_inside(const flash_in_memory* memory, uint32_t offset,
                      uint32_t length) {
  return offset <= memory->size_bytes && memory->size_bytes - offset >= length;
}

static int32_t memory_read(void* ctx, uint32_t offset, void* out,
                           uint32_t length) {
  const flash_in_memory* memory = ctx;
  if(is_inside(memory, offset, length) == false) return -1;
  memcpy(out, memory->bytes_or_null_when_closed + offset, length);
  return 0;
}

static int32_t memory_erase(void* ctx, uint32_t offset, uint32_t length) {
  flash_in_memory* memory = ctx;
  if(is_inside(memory, offset, length) == false) return -1;
  memset(memory->bytes_or_null_when_closed + offset, ERASED_BYTE, length);
  return 0;
}

static int32_t memory_program_clearing_bits_only_as_nor_does(void* ctx,
                                                             uint32_t offset,
                                                             const void* data,
                                                             uint32_t length) {
  flash_in_memory* memory = ctx;
  const uint8_t* programmed = data;
  if(is_inside(memory, offset, length) == false) return -1;
  uint8_t* stored = memory->bytes_or_null_when_closed + offset;
  for(uint32_t i = 0; i < length; i++) stored[i] &= programmed[i];
  return 0;
}

int32_t flash_in_memory_open(flash_in_memory* memory, uint32_t size_bytes,
                             uint32_t sector_bytes, uint32_t page_bytes,
                             sc_flash* flash) {
  memory->bytes_or_null_when_closed = malloc(size_bytes);
  memory->size_bytes = size_bytes;
  memset(flash, 0, sizeof *flash);
  if(memory->bytes_or_null_when_closed == NULL) return -1;
  memset(memory->bytes_or_null_when_closed, ERASED_BYTE, size_bytes);
  flash->read = memory_read;
  flash->erase = memory_erase;
  flash->program = memory_program_clearing_bits_only_as_nor_does;
  flash->ctx = memory;
  flash->sector_multiple_region_bytes = size_bytes;
  flash->sector_bytes = sector_bytes;
  flash->page_bytes = page_bytes;
  return 0;
}
