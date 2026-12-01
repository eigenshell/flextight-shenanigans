/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "http.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "sc_api_reply.h"
#include "sc_http.h"

void http_fill_request(http_req* filled, const sc_http_request* parsed) {
  snprintf(filled->method, sizeof filled->method, "%s", parsed->method);
  snprintf(filled->path, sizeof filled->path, "%s", parsed->decoded_path);
  snprintf(filled->query, sizeof filled->query, "%s", parsed->raw_query);
  snprintf(filled->target, sizeof filled->target, "%s", parsed->raw_target);
  snprintf(filled->host, sizeof filled->host, "%s", parsed->host);
  snprintf(filled->last_event_id, sizeof filled->last_event_id, "%s",
           parsed->last_event_id);
  snprintf(filled->if_none_match, sizeof filled->if_none_match, "%s",
           parsed->if_none_match);
  snprintf(filled->token, sizeof filled->token, "%s", parsed->token);
  snprintf(filled->websocket_key, sizeof filled->websocket_key, "%s",
           parsed->websocket_key);
  filled->is_websocket = parsed->is_websocket;
  filled->is_keep_alive = parsed->is_keep_alive;
  filled->body = "";
  filled->body_length_bytes = 0;
}

int http_check_length(const char* path, uint64_t body_length_bytes) {
  if(body_length_bytes > HTTP_UPLOAD_BODY_MAX ||
     (body_length_bytes > HTTP_BODY_MAX_BYTES &&
      strcmp(path, HTTP_UPLOAD_PATH) != 0)) {
    return 413;
  }
  return 0;
}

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
  size_t i;
  for(i = 0; dot && i < sizeof map / sizeof map[0]; i++)
    if(strcmp(dot, map[i][0]) == 0) return map[i][1];
  return "application/octet-stream";
}

typedef struct file_state {
  FILE* file;
  uint64_t bytes_left_of_length_at_open;
} file_state;

static int32_t next_file(void* state, char* out, size_t capacity) {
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
  struct stat st;
  FILE* file = fopen(path, "rb");
  if(file == NULL || fstat(fileno(file), &st) != 0 || !S_ISREG(st.st_mode)) {
    if(file != NULL) fclose(file);
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  file_state* f = sc_api_reply_state(reply, sizeof *f);
  f->file = file;
  f->bytes_left_of_length_at_open = (uint64_t)st.st_size;
  sc_api_reply_pieces(reply, 200, mime(path), cache_control,
                      (uint64_t)st.st_size, next_file, end_file, f);
  if(etag_or_null != NULL) sc_api_reply_set_etag(reply, etag_or_null);
}

void http_reply_file(sc_api_reply* reply, const char* path) {
  reply_file(reply, path, "no-store", NULL);
}

void http_reply_static(sc_api_reply* reply, const char* path,
                       const char* if_none_match) {
  char tag[48];
  struct stat st;
  if(stat(path, &st) || !S_ISREG(st.st_mode)) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  snprintf(tag, sizeof tag, "\"%lx-%lx\"", (unsigned long)st.st_size,
           (unsigned long)st.st_mtime);
  if(if_none_match && strcmp(if_none_match, tag) == 0) {
    sc_api_reply_not_modified(reply, "no-cache", tag);
    return;
  }
  reply_file(reply, path, "no-cache", tag);
}
