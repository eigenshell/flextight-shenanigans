/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "file_write_windows.h"

#include <io.h>
#include <stdbool.h>
#include <stdio.h>

#define TEMP_PATH_BYTES 420
#define TEMP_SUFFIX ".tmp"

int32_t file_write_windows_replace(const char* from_path, const char* to_path) {
  return MoveFileExA(from_path, to_path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0
           ? 0
           : -1;
}

static bool is_flushed_to_disk(FILE* file) {
  return fflush(file) == 0 && _commit(_fileno(file)) == 0;
}

int32_t file_write_windows_whole_and_sync(const char* path, const char* bytes,
                                          size_t length_bytes) {
  char temp_path[TEMP_PATH_BYTES];
  int written = snprintf(temp_path, sizeof temp_path, "%s" TEMP_SUFFIX, path);
  if(written < 0 || (size_t)written >= sizeof temp_path) return -1;
  FILE* file = fopen(temp_path, "wb");
  if(file == NULL) return -1;
  bool is_whole = fwrite(bytes, 1, length_bytes, file) == length_bytes;
  is_whole = is_flushed_to_disk(file) && is_whole;
  is_whole = fclose(file) == 0 && is_whole;
  if(is_whole && file_write_windows_replace(temp_path, path) == 0) return 0;
  remove(temp_path);
  return -1;
}
