/* SPDX-License-Identifier: GPL-2.0-or-later */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* pread, pwrite, mkstemp */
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

/* bytes moved per read or write while erasing and programming */
#define CHUNK_BYTES 4096
#define ERASED_BYTE 0xFF

/* true when offset and length lie inside the region */
static bool is_inside(const flash_file* file, uint32_t offset,
                      uint32_t length) {
  return offset <= file->size && file->size - offset >= length;
}

/* reads length bytes at offset, whole; 0 or -1 */
static int32_t read_all(int descriptor, uint32_t offset, uint8_t* out,
                        uint32_t length) {
  uint32_t done = 0;
  while(done < length) {
    ssize_t got =
      pread(descriptor, out + done, length - done, (off_t)offset + (off_t)done);
    if(got < 0 && errno == EINTR) continue;
    if(got <= 0) return -1;
    /* safe: got is positive and at most length - done */
    done += (uint32_t)got;
  }
  return 0;
}

/* writes length bytes at offset, whole; 0 or -1 */
static int32_t write_all(int descriptor, uint32_t offset, const uint8_t* data,
                         uint32_t length) {
  uint32_t done = 0;
  while(done < length) {
    ssize_t put = pwrite(descriptor, data + done, length - done,
                         (off_t)offset + (off_t)done);
    if(put < 0 && errno == EINTR) continue;
    if(put <= 0) return -1;
    /* safe: put is positive and at most length - done */
    done += (uint32_t)put;
  }
  return 0;
}

static int32_t file_read(void* ctx, uint32_t offset, void* out,
                         uint32_t length) {
  flash_file* file = ctx;
  if(is_inside(file, offset, length) == false) return -1;
  return read_all(file->descriptor, offset, out, length);
}

static int32_t file_erase(void* ctx, uint32_t offset, uint32_t length) {
  flash_file* file = ctx;
  uint8_t erased[CHUNK_BYTES];
  if(is_inside(file, offset, length) == false) return -1;
  memset(erased, ERASED_BYTE, sizeof erased);
  for(uint32_t done = 0; done < length; done += CHUNK_BYTES) {
    uint32_t piece = length - done;
    if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
    if(write_all(file->descriptor, offset + done, erased, piece) != 0)
      return -1;
  }
  return 0;
}

static int32_t file_program(void* ctx, uint32_t offset, const void* data,
                            uint32_t length) {
  flash_file* file = ctx;
  const uint8_t* bytes = data;
  uint8_t merged[CHUNK_BYTES];
  if(is_inside(file, offset, length) == false) return -1;
  for(uint32_t done = 0; done < length; done += CHUNK_BYTES) {
    uint32_t piece = length - done;
    if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
    if(read_all(file->descriptor, offset + done, merged, piece) != 0) return -1;
    /* NOR: programming only clears bits */
    for(uint32_t i = 0; i < piece; i++) merged[i] &= bytes[done + i];
    if(write_all(file->descriptor, offset + done, merged, piece) != 0)
      return -1;
  }
  return 0;
}

int32_t flash_file_open(flash_file* file, const char* path, uint32_t size,
                        uint32_t sector_bytes, uint32_t page_bytes,
                        sc_flash* flash) {
  char temporary[] = "/tmp/ftwebd_flash.XXXXXX";
  file->size = size;
  if(path == NULL) {
    file->descriptor = mkstemp(temporary);
    /* gone from the folder now, kept while it is open */
    if(file->descriptor >= 0) unlink(temporary);
  } else {
    file->descriptor = open(path, O_RDWR | O_CREAT, 0600);
  }
  if(file->descriptor < 0) return -1;
  struct stat status;
  if(fstat(file->descriptor, &status) != 0) {
    flash_file_close(file);
    return -1;
  }
  /* a new or short file: the missing part is erased flash */
  if(status.st_size < (off_t)size) {
    /* safe: st_size is below size here, so it fits 32 bits */
    uint32_t old_end = (uint32_t)status.st_size;
    uint8_t erased[CHUNK_BYTES];
    memset(erased, ERASED_BYTE, sizeof erased);
    for(uint32_t at = old_end; at < size; at += CHUNK_BYTES) {
      uint32_t piece = size - at;
      if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
      if(write_all(file->descriptor, at, erased, piece) != 0) {
        flash_file_close(file);
        return -1;
      }
    }
  }
  flash->read = file_read;
  flash->erase = file_erase;
  flash->program = file_program;
  flash->ctx = file;
  flash->size = size;
  flash->sector_bytes = sector_bytes;
  flash->page_bytes = page_bytes;
  return 0;
}

void flash_file_close(flash_file* file) {
  if(file->descriptor >= 0) close(file->descriptor);
  file->descriptor = -1;
}
