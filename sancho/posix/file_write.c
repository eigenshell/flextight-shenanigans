/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "file_write.h"

#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define MODE_ONLY_THE_OWNER_READS_AND_WRITES 0600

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

static FILE* open_private_file(const char* path) {
  int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                        MODE_ONLY_THE_OWNER_READS_AND_WRITES);
  if(descriptor < 0) return NULL;
  FILE* file = NULL;
  if(fchmod(descriptor, MODE_ONLY_THE_OWNER_READS_AND_WRITES) == 0)
    file = fdopen(descriptor, "wb");
  if(file == NULL) close(descriptor);
  return file;
}

static int write_whole_through_temp_file(const char* path, const char* bytes,
                                         size_t length_bytes,
                                         int is_flushed_to_disk,
                                         bool is_only_for_the_owner) {
  char temp_path[420];
  FILE* f;
  int rc;
  if((size_t)snprintf(temp_path, sizeof temp_path, "%s.tmp", path) >=
     sizeof temp_path) {
    return -1;
  }
  f = is_only_for_the_owner ? open_private_file(temp_path)
                            : fopen(temp_path, "wb");
  if(!f) return -1;
  rc = fwrite(bytes, 1, length_bytes, f) != length_bytes;
  if(is_flushed_to_disk) rc |= flush_to_disk(f) != 0;
  rc |= fclose(f) != 0;
  return rename_over_or_remove(temp_path, path, rc);
}

int file_write_whole(const char* path, const char* bytes, size_t length_bytes) {
  return write_whole_through_temp_file(path, bytes, length_bytes, 0, false);
}

int file_write_whole_and_sync(const char* path, const char* bytes,
                              size_t length_bytes) {
  return write_whole_through_temp_file(path, bytes, length_bytes, 1, false);
}

int file_write_whole_and_sync_only_the_owner_reads(const char* path,
                                                   const char* bytes,
                                                   size_t length_bytes) {
  return write_whole_through_temp_file(path, bytes, length_bytes, 1, true);
}
