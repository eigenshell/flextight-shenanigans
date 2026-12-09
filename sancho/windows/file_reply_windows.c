/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "file_reply_windows.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "sc_api_reply.h"

#define ETAG_BYTES 48

static const char* mime(const char* path) {
  static const char* const map[][2] = {
    {".html", "text/html; charset=utf-8"},
    {".js", "text/javascript"},
    {".css", "text/css"},
    {".png", "image/png"},
    {".jpg", "image/jpeg"},
    {".wasm", "application/wasm"},
    {".json", "application/json"},
    {".txt", "text/plain; charset=utf-8"},
    {".job", "text/plain; charset=utf-8"},
    {".print", "text/plain; charset=utf-8"},
  };
  const char* dot = strrchr(path, '.');
  for(size_t i = 0; dot != NULL && i < sizeof map / sizeof map[0]; i++)
    if(strcmp(dot, map[i][0]) == 0) return map[i][1];
  return "application/octet-stream";
}

typedef struct file_state {
  FILE* file;
  uint64_t bytes_left_of_length_at_open;
} file_state;

static int32_t next_piece(void* state, char* out, size_t capacity) {
  file_state* f = state;
  size_t want = f->bytes_left_of_length_at_open < capacity
                  ? (size_t)f->bytes_left_of_length_at_open
                  : capacity;
  if(want == 0) return 0;
  size_t got = fread(out, 1, want, f->file);
  if(got == 0) return -1;
  f->bytes_left_of_length_at_open -= got;
  return sc_api_pulled_length_or_failed(got);
}

static void end_file(void* state) { fclose(((file_state*)state)->file); }

static void reply_file(sc_api_reply* reply, const char* path,
                       const char* cache_control, const char* etag_or_null) {
  struct stat status;
  FILE* file = fopen(path, "rb");
  if(file == NULL ||
     fstat(_fileno(file), &status) != 0 ||
     S_ISREG(status.st_mode) == false) {
    if(file != NULL) fclose(file);
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  file_state* f = sc_api_reply_state(reply, sizeof *f);
  f->file = file;
  f->bytes_left_of_length_at_open = (uint64_t)status.st_size;
  sc_api_reply_pieces(reply, 200, mime(path), cache_control,
                      (uint64_t)status.st_size, next_piece, end_file, f);
  if(etag_or_null != NULL) sc_api_reply_set_etag(reply, etag_or_null);
}

void file_reply_windows_no_store(sc_api_reply* reply, const char* path) {
  reply_file(reply, path, "no-store", NULL);
}

void file_reply_windows_static(sc_api_reply* reply, const char* path,
                               const char* if_none_match) {
  char tag[ETAG_BYTES];
  struct stat status;
  if(stat(path, &status) != 0 || S_ISREG(status.st_mode) == false) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  snprintf(tag, sizeof tag, "\"%lx-%lx\"", (unsigned long)status.st_size,
           (unsigned long)status.st_mtime);
  if(if_none_match != NULL && strcmp(if_none_match, tag) == 0) {
    sc_api_reply_not_modified(reply, "no-cache", tag);
    return;
  }
  reply_file(reply, path, "no-cache", tag);
}
