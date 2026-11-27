/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_FLASH_FILE_H
#define FTWEBD_FLASH_FILE_H

/* A flash region (sc_flash.h) kept in a file, for the host: ftwebd_fake
 * holds the Pico's data partition in one. NOR's rules are kept: erase
 * writes 0xFF, program can only clear bits (it ANDs into what is
 * there). POSIX only. */

#include <stdint.h>

#include "sc_flash.h"

/* An open flash file. */
typedef struct flash_file {
  /* the file's descriptor; -1 when closed */
  int descriptor;
  /* the region's bytes (the file is at least this long) */
  uint32_t size;
} flash_file;

/* Opens path as a region of size bytes, sectors of sector_bytes and
 * pages of page_bytes, creating it when missing; bytes past the file's
 * old end read as erased (0xFF). path NULL: a temporary file, deleted
 * at once (it lives as long as the process). flash receives the
 * sc_flash view, its ctx the file.
 * Returns 0, or -1 (the file cannot be opened or grown; file closed). */
int32_t flash_file_open(flash_file* file, const char* path, uint32_t size,
                        uint32_t sector_bytes, uint32_t page_bytes,
                        sc_flash* flash);

/* Closes the file (nothing open: nothing happens); descriptor -1. */
void flash_file_close(flash_file* file);

#endif
