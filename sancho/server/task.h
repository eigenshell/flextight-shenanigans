/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_TASK_H
#define FTWEBD_TASK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int task_write_file(const char* path, const char* bytes, size_t length_bytes);

int task_sync_file(const char* path, const char* bytes, size_t length_bytes);

int task_sync_file_only_the_owner_reads(const char* path, const char* bytes,
                                        size_t length_bytes);

#endif
