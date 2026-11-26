/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Flash as Sancho's portable code sees it: one region of erase sectors.
 * Pico: the data partition or an update slot (flash_range_*); host
 * tests and ftwebd: a file. Offsets are relative to the region. */
#ifndef SC_FLASH_H
#define SC_FLASH_H

#include <stdint.h>

typedef struct sc_flash {
  /* 0 or -1; any offset and length inside the region */
  int32_t (*read)(void* ctx, uint32_t offset, void* out, uint32_t length);
  /* 0 or -1; offset and length are multiples of sector_bytes */
  int32_t (*erase)(void* ctx, uint32_t offset, uint32_t length);
  /* 0 or -1; offset and length are multiples of page_bytes; the range
   * was erased first */
  int32_t (*program)(void* ctx, uint32_t offset, const void* data,
                     uint32_t length);
  /* the platform's handle, passed back to each call */
  void* ctx;
  /* region bytes, a multiple of sector_bytes */
  uint32_t size;
  /* erase unit: 4096 on the RP2350 */
  uint32_t sector_bytes;
  /* program unit: 256 on the RP2350 */
  uint32_t page_bytes;
} sc_flash;

#endif
