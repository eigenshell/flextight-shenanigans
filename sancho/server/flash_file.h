/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_FLASH_FILE_H
#define FTWEBD_FLASH_FILE_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

typedef struct flash_file {
  int descriptor_or_minus_one_when_closed;
  uint32_t size_bytes;
  bool has_writes_not_yet_on_the_disk;
} flash_file;

int32_t flash_file_open(flash_file* file,
                        const char* path_or_null_for_a_temporary_file,
                        uint32_t size_bytes, uint32_t sector_bytes,
                        uint32_t page_bytes, sc_flash* flash);

int32_t flash_file_sync_when_written(flash_file* file);

void flash_file_close(flash_file* file);

#endif
