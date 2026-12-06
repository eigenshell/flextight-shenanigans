/* SPDX-License-Identifier: GPL-2.0-or-later */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "flash_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHUNK_BYTES 4096
#define ERASED_BYTE 0xFF

static bool is_inside(const flash_file* file, uint32_t offset,
                      uint32_t length) {
  return offset <= file->size_bytes && file->size_bytes - offset >= length;
}

static int32_t read_all(int descriptor, uint32_t offset, uint8_t* out,
                        uint32_t length) {
  uint32_t done = 0;
  while(done < length) {
    ssize_t got =
      pread(descriptor, out + done, length - done, (off_t)offset + (off_t)done);
    if(got < 0 && errno == EINTR) continue;
    if(got <= 0) return -1;
    done += (uint32_t)got;
  }
  return 0;
}

static int32_t write_all(int descriptor, uint32_t offset, const uint8_t* data,
                         uint32_t length) {
  uint32_t done = 0;
  while(done < length) {
    ssize_t put = pwrite(descriptor, data + done, length - done,
                         (off_t)offset + (off_t)done);
    if(put < 0 && errno == EINTR) continue;
    if(put <= 0) return -1;
    done += (uint32_t)put;
  }
  return 0;
}

static void program_like_nor_by_clearing_bits_only(uint8_t* stored,
                                                   const uint8_t* programmed,
                                                   uint32_t length) {
  for(uint32_t i = 0; i < length; i++) stored[i] &= programmed[i];
}

static int32_t file_read(void* ctx, uint32_t offset, void* out,
                         uint32_t length) {
  flash_file* file = ctx;
  if(is_inside(file, offset, length) == false) return -1;
  return read_all(file->descriptor_or_minus_one_when_closed, offset, out,
                  length);
}

static int32_t file_erase(void* ctx, uint32_t offset, uint32_t length) {
  flash_file* file = ctx;
  uint8_t erased[CHUNK_BYTES];
  if(is_inside(file, offset, length) == false) return -1;
  file->has_writes_not_yet_on_the_disk = true;
  memset(erased, ERASED_BYTE, sizeof erased);
  for(uint32_t done = 0; done < length; done += CHUNK_BYTES) {
    uint32_t piece = length - done;
    if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
    if(write_all(file->descriptor_or_minus_one_when_closed, offset + done,
                 erased, piece) != 0) {
      return -1;
    }
  }
  return 0;
}

static int32_t file_program(void* ctx, uint32_t offset, const void* data,
                            uint32_t length) {
  flash_file* file = ctx;
  const uint8_t* bytes = data;
  uint8_t merged[CHUNK_BYTES];
  if(is_inside(file, offset, length) == false) return -1;
  file->has_writes_not_yet_on_the_disk = true;
  for(uint32_t done = 0; done < length; done += CHUNK_BYTES) {
    uint32_t piece = length - done;
    if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
    if(read_all(file->descriptor_or_minus_one_when_closed, offset + done,
                merged, piece) != 0) {
      return -1;
    }
    program_like_nor_by_clearing_bits_only(merged, bytes + done, piece);
    if(write_all(file->descriptor_or_minus_one_when_closed, offset + done,
                 merged, piece) != 0) {
      return -1;
    }
  }
  return 0;
}

static int open_temporary_file_unlinked_while_open(void) {
  char temporary[] = "/tmp/ftwebd_flash.XXXXXX";
  int descriptor = mkstemp(temporary);
  if(descriptor >= 0) unlink(temporary);
  return descriptor;
}

static int32_t erase_from_old_end_to_size(flash_file* file,
                                          const struct stat* status) {
  if(status->st_size >= (off_t)file->size_bytes) return 0;
  uint32_t old_end = (uint32_t)status->st_size;
  uint8_t erased[CHUNK_BYTES];
  memset(erased, ERASED_BYTE, sizeof erased);
  for(uint32_t at = old_end; at < file->size_bytes; at += CHUNK_BYTES) {
    uint32_t piece = file->size_bytes - at;
    if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
    if(write_all(file->descriptor_or_minus_one_when_closed, at, erased,
                 piece) != 0) {
      return -1;
    }
  }
  return 0;
}

int32_t flash_file_open(flash_file* file,
                        const char* path_or_null_for_a_temporary_file,
                        uint32_t size_bytes, uint32_t sector_bytes,
                        uint32_t page_bytes, sc_flash* flash) {
  file->size_bytes = size_bytes;
  file->has_writes_not_yet_on_the_disk = false;
  if(path_or_null_for_a_temporary_file == NULL) {
    file->descriptor_or_minus_one_when_closed =
      open_temporary_file_unlinked_while_open();
  } else {
    file->descriptor_or_minus_one_when_closed =
      open(path_or_null_for_a_temporary_file, O_RDWR | O_CREAT, 0600);
  }
  if(file->descriptor_or_minus_one_when_closed < 0) return -1;
  struct stat status;
  if(fstat(file->descriptor_or_minus_one_when_closed, &status) != 0) {
    flash_file_close(file);
    return -1;
  }
  if(erase_from_old_end_to_size(file, &status) != 0) {
    flash_file_close(file);
    return -1;
  }
  flash->read = file_read;
  flash->erase = file_erase;
  flash->program = file_program;
  flash->ctx = file;
  flash->sector_multiple_region_bytes = size_bytes;
  flash->sector_bytes = sector_bytes;
  flash->page_bytes = page_bytes;
  return 0;
}

int32_t flash_file_sync_when_written(flash_file* file) {
  if(file->has_writes_not_yet_on_the_disk == false) return 0;
  if(file->descriptor_or_minus_one_when_closed < 0) return -1;
  int answer;
  do {
    answer = fsync(file->descriptor_or_minus_one_when_closed);
  } while(answer != 0 && errno == EINTR);
  if(answer != 0) return -1;
  file->has_writes_not_yet_on_the_disk = false;
  return 0;
}

void flash_file_close(flash_file* file) {
  if(file->descriptor_or_minus_one_when_closed >= 0) {
    close(file->descriptor_or_minus_one_when_closed);
  }
  file->descriptor_or_minus_one_when_closed = -1;
}
