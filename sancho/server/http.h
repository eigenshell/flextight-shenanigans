/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_HTTP_H
#define FTWEBD_HTTP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api_reply.h"
#include "sc_http.h"

#define HTTP_BODY_MAX_BYTES (16 * 1024)
#define HTTP_UPLOAD_PATH "/setup/microcode"
#define HTTP_UPLOAD_BODY_MAX (64 * 1024)
#define HTTP_TOKEN_CAPACITY_BYTES 72
#define HTTP_WEBSOCKET_KEY_CAPACITY_BYTES 32

typedef struct {
  char method[8];
  char path[512];
  char query[2048];
  char last_event_id[24];
  char if_none_match[48];
  char host[256];
  char target[2560];
  char token[HTTP_TOKEN_CAPACITY_BYTES];
  bool is_keep_alive;
  bool is_websocket;
  char websocket_key[HTTP_WEBSOCKET_KEY_CAPACITY_BYTES];
  const char* body;
  size_t body_length_bytes;
} http_req;

void http_fill_request(http_req* filled, const sc_http_request* parsed);

int http_check_length(const char* path, uint64_t body_length_bytes);

void http_reply_file(sc_api_reply* reply, const char* path);
void http_reply_static(sc_api_reply* reply, const char* path,
                       const char* if_none_match);

#endif
