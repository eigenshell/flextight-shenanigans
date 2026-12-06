/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FLASH_IN_MEMORY_H
#define FLASH_IN_MEMORY_H

#include <stdint.h>

#include "sc_flash.h"

typedef struct flash_in_memory {
  uint8_t* bytes_or_null_when_closed;
  uint32_t size_bytes;
} flash_in_memory;

int32_t flash_in_memory_open(flash_in_memory* memory, uint32_t size_bytes,
                             uint32_t sector_bytes, uint32_t page_bytes,
                             sc_flash* flash);

#endif
