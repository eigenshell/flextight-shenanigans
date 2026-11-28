/* SPDX-License-Identifier: GPL-2.0-or-later */
/* http.h */
#define _POSIX_C_SOURCE 200809L /* fileno */
#include "http.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "sc_api_reply.h"
#include "sc_http.h"

void http_fill_request(http_req* r, const sc_http_request* request) {
  snprintf(r->method, sizeof r->method, "%s", request->method);
  snprintf(r->path, sizeof r->path, "%s", request->path);
  snprintf(r->query, sizeof r->query, "%s", request->query);
  snprintf(r->target, sizeof r->target, "%s", request->target);
  snprintf(r->host, sizeof r->host, "%s", request->host);
  snprintf(r->last_event_id, sizeof r->last_event_id, "%s",
           request->last_event_id);
  snprintf(r->if_none_match, sizeof r->if_none_match, "%s",
           request->if_none_match);
  snprintf(r->token, sizeof r->token, "%s", request->token);
  snprintf(r->websocket_key, sizeof r->websocket_key, "%s",
           request->websocket_key);
  r->is_websocket = request->is_websocket;
  r->is_keep_alive = request->is_keep_alive;
  r->body = NULL;
  r->nbody = 0;
}

int http_check_length(const char* path, uint64_t length) {
  /* only the microcode's route takes more than HTTP_BODY_MAX */
  if(length > HTTP_UPLOAD_BODY_MAX ||
     (length > HTTP_BODY_MAX && strcmp(path, HTTP_UPLOAD_PATH) != 0)) {
    return 413;
  }
  return 0;
}

void http_free(http_req* r) {
  free(r->body);
  r->body = NULL;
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

/* a file's pieces: what is left of its length (a file that grew is
 * cut there; one that shrank fails the reply) */
typedef struct file_state {
  FILE* file;
  uint64_t left;
} file_state;

static int32_t next_file(void* state, char* out, size_t capacity) {
  file_state* f = state;
  size_t want = f->left < capacity ? (size_t)f->left : capacity;
  if(want == 0) return 0;
  size_t got = fread(out, 1, want, f->file);
  if(got == 0) return -1;
  f->left -= got;
  /* safe: got <= capacity, which a pull keeps far below 2 GB */
  return (int32_t)got;
}

static void end_file(void* state) { fclose(((file_state*)state)->file); }

/* path's bytes with cache and etag (NULL: none); 404 when it is not a
 * file */
static void reply_file(sc_api_reply* reply, const char* path, const char* cache,
                       const char* etag) {
  struct stat st;
  FILE* file = fopen(path, "rb");
  if(file == NULL || fstat(fileno(file), &st) != 0 || !S_ISREG(st.st_mode)) {
    if(file != NULL) fclose(file);
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  file_state* f = sc_api_reply_state(reply, sizeof *f);
  f->file = file;
  f->left = (uint64_t)st.st_size;
  sc_api_reply_pieces(reply, 200, mime(path), cache, (uint64_t)st.st_size,
                      next_file, end_file, f);
  if(etag != NULL) sc_api_reply_set_etag(reply, etag);
}

void http_reply_file(sc_api_reply* reply, const char* path) {
  reply_file(reply, path, "no-store", NULL);
}

void http_reply_static(sc_api_reply* reply, const char* path, const char* inm) {
  char tag[48];
  struct stat st;
  if(stat(path, &st) || !S_ISREG(st.st_mode)) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  snprintf(tag, sizeof tag, "\"%lx-%lx\"", (unsigned long)st.st_size,
           (unsigned long)st.st_mtime);
  if(inm && strcmp(inm, tag) == 0) {
    sc_api_reply_not_modified(reply, "no-cache", tag);
    return;
  }
  reply_file(reply, path, "no-cache", tag);
}
