/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_FLASH_H
#define SC_FLASH_H

#include <stdint.h>

typedef struct sc_flash {
  int32_t (*read)(void* ctx, uint32_t offset_in_region, void* out,
                  uint32_t length);
  int32_t (*erase)(void* ctx, uint32_t sector_aligned_offset,
                   uint32_t sector_multiple_length);
  int32_t (*program)(void* ctx, uint32_t erased_page_aligned_offset,
                     const void* data, uint32_t page_multiple_length);
  void* ctx;
  uint32_t sector_multiple_region_bytes;
  uint32_t sector_bytes;
  uint32_t page_bytes;
} sc_flash;

#endif
