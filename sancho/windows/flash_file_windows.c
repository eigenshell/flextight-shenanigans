/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "flash_file_windows.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_flash.h"

#define CHUNK_BYTES 4096
#define ERASED_BYTE 0xFF

static HANDLE handle_of(const flash_file_windows* file) {
  return (HANDLE)file->file_handle_or_null_when_closed;
}

static bool is_inside(const flash_file_windows* file, uint32_t offset,
                      uint32_t length) {
  return offset <= file->size_bytes && file->size_bytes - offset >= length;
}

static OVERLAPPED at_offset(uint32_t offset) {
  OVERLAPPED position;
  memset(&position, 0, sizeof position);
  position.Offset = offset;
  return position;
}

static int32_t read_all(HANDLE handle, uint32_t offset, uint8_t* out,
                        uint32_t length) {
  uint32_t done = 0;
  while(done < length) {
    OVERLAPPED position = at_offset(offset + done);
    DWORD got = 0;
    if(ReadFile(handle, out + done, length - done, &got, &position) == FALSE ||
       got == 0)
      return -1;
    done += got;
  }
  return 0;
}

static int32_t write_all(HANDLE handle, uint32_t offset, const uint8_t* data,
                         uint32_t length) {
  uint32_t done = 0;
  while(done < length) {
    OVERLAPPED position = at_offset(offset + done);
    DWORD put = 0;
    if(WriteFile(handle, data + done, length - done, &put, &position) ==
         FALSE ||
       put == 0)
      return -1;
    done += put;
  }
  return 0;
}

static void program_like_nor_by_clearing_bits_only(uint8_t* stored,
                                                   const uint8_t* programmed,
                                                   uint32_t length) {
  for(uint32_t i = 0; i < length; i++) stored[i] &= programmed[i];
}

static int32_t erase_range(HANDLE handle, uint32_t offset, uint32_t length) {
  uint8_t erased[CHUNK_BYTES];
  memset(erased, ERASED_BYTE, sizeof erased);
  for(uint32_t done = 0; done < length; done += CHUNK_BYTES) {
    uint32_t piece = length - done;
    if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
    if(write_all(handle, offset + done, erased, piece) != 0) return -1;
  }
  return 0;
}

static int32_t file_read(void* ctx, uint32_t offset, void* out,
                         uint32_t length) {
  flash_file_windows* file = ctx;
  if(is_inside(file, offset, length) == false) return -1;
  return read_all(handle_of(file), offset, out, length);
}

static int32_t file_erase(void* ctx, uint32_t offset, uint32_t length) {
  flash_file_windows* file = ctx;
  if(is_inside(file, offset, length) == false) return -1;
  file->has_writes_not_yet_on_the_disk = true;
  return erase_range(handle_of(file), offset, length);
}

static int32_t file_program(void* ctx, uint32_t offset, const void* data,
                            uint32_t length) {
  flash_file_windows* file = ctx;
  const uint8_t* bytes = data;
  uint8_t merged[CHUNK_BYTES];
  if(is_inside(file, offset, length) == false) return -1;
  file->has_writes_not_yet_on_the_disk = true;
  for(uint32_t done = 0; done < length; done += CHUNK_BYTES) {
    uint32_t piece = length - done;
    if(piece > CHUNK_BYTES) piece = CHUNK_BYTES;
    if(read_all(handle_of(file), offset + done, merged, piece) != 0) return -1;
    program_like_nor_by_clearing_bits_only(merged, bytes + done, piece);
    if(write_all(handle_of(file), offset + done, merged, piece) != 0) return -1;
  }
  return 0;
}

static void close_the_file(flash_file_windows* file) {
  if(file->file_handle_or_null_when_closed != NULL)
    CloseHandle(handle_of(file));
  file->file_handle_or_null_when_closed = NULL;
}

static int32_t erase_from_old_end_to_size(flash_file_windows* file) {
  LARGE_INTEGER old_size;
  if(GetFileSizeEx(handle_of(file), &old_size) == FALSE) return -1;
  if(old_size.QuadPart >= (LONGLONG)file->size_bytes) return 0;
  uint32_t old_end = (uint32_t)old_size.QuadPart;
  return erase_range(handle_of(file), old_end, file->size_bytes - old_end);
}

int32_t flash_file_windows_open(flash_file_windows* file, const char* path,
                                uint32_t size_bytes, uint32_t sector_bytes,
                                uint32_t page_bytes, sc_flash* flash) {
  file->size_bytes = size_bytes;
  file->has_writes_not_yet_on_the_disk = false;
  HANDLE handle = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  file->file_handle_or_null_when_closed =
    handle == INVALID_HANDLE_VALUE ? NULL : handle;
  if(file->file_handle_or_null_when_closed == NULL) return -1;
  if(erase_from_old_end_to_size(file) != 0) {
    close_the_file(file);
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

int32_t flash_file_windows_sync_when_written(flash_file_windows* file) {
  if(file->has_writes_not_yet_on_the_disk == false) return 0;
  if(file->file_handle_or_null_when_closed == NULL) return -1;
  if(FlushFileBuffers(handle_of(file)) == FALSE) return -1;
  file->has_writes_not_yet_on_the_disk = false;
  return 0;
}
