/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "task.h"

#include <inttypes.h>
#include <stdio.h>
#include <unistd.h>

static int rename_over_or_remove(const char* temp_path, const char* path,
                                 int write_failed) {
  int failed = write_failed || rename(temp_path, path) != 0;
  if(failed) remove(temp_path);
  return failed ? -1 : 0;
}

static int flush_to_disk(FILE* f) {
  if(fflush(f) != 0) return -1;
  return fsync(fileno(f)) == 0 ? 0 : -1;
}

static int write_whole_through_temp_file(const char* path, const char* bytes,
                                         size_t length_bytes,
                                         int is_flushed_to_disk) {
  char temp_path[420];
  FILE* f;
  int rc;
  if((size_t)snprintf(temp_path, sizeof temp_path, "%s.tmp", path) >=
     sizeof temp_path) {
    return -1;
  }
  f = fopen(temp_path, "wb");
  if(!f) return -1;
  rc = fwrite(bytes, 1, length_bytes, f) != length_bytes;
  if(is_flushed_to_disk) rc |= flush_to_disk(f) != 0;
  rc |= fclose(f) != 0;
  return rename_over_or_remove(temp_path, path, rc);
}

int task_write_file(const char* path, const char* bytes, size_t length_bytes) {
  return write_whole_through_temp_file(path, bytes, length_bytes, 0);
}

int task_sync_file(const char* path, const char* bytes, size_t length_bytes) {
  return write_whole_through_temp_file(path, bytes, length_bytes, 1);
}
