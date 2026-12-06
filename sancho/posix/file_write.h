/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_FILE_WRITE_H
#define FTWEBD_FILE_WRITE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int file_write_whole(const char* path, const char* bytes, size_t length_bytes);

int file_write_whole_and_sync(const char* path, const char* bytes,
                              size_t length_bytes);

int file_write_whole_and_sync_only_the_owner_reads(const char* path,
                                                   const char* bytes,
                                                   size_t length_bytes);

#endif
