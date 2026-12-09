/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FILE_WRITE_WINDOWS_H
#define FILE_WRITE_WINDOWS_H

#include <stddef.h>
#include <stdint.h>

int32_t file_write_windows_whole_and_sync(const char* path, const char* bytes,
                                          size_t length_bytes);

int32_t file_write_windows_replace(const char* from_path, const char* to_path);

#endif
