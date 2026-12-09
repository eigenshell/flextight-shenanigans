/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FLASH_FILE_WINDOWS_H
#define FLASH_FILE_WINDOWS_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

typedef struct flash_file_windows {
  void* file_handle_or_null_when_closed;
  uint32_t size_bytes;
  bool has_writes_not_yet_on_the_disk;
} flash_file_windows;

int32_t flash_file_windows_open(flash_file_windows* file, const char* path,
                                uint32_t size_bytes, uint32_t sector_bytes,
                                uint32_t page_bytes, sc_flash* flash);

int32_t flash_file_windows_sync_when_written(flash_file_windows* file);

#endif
