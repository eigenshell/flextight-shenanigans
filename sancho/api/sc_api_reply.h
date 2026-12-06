/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_API_REPLY_H
#define SC_API_REPLY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_http.h"

#define SC_API_FIXED_MAX 1024
#define SC_API_PIECE_MAX 3072
#define SC_API_HEAD_AND_CHUNK_FRAME_MAX 512
#define SC_API_PULL_MIN (SC_API_PIECE_MAX + SC_API_HEAD_AND_CHUNK_FRAME_MAX)
#define SC_API_STATE_MAX 64

typedef int32_t sc_api_pieces_function(void* state, char* out, size_t capacity);

typedef int32_t sc_api_stream_function(void* state, char* out, size_t capacity);

typedef void sc_api_end_function(void* state);

typedef enum sc_api_body {
  SC_API_BODY_FIXED,
  SC_API_BODY_BORROWED,
  SC_API_BODY_PIECES,
  SC_API_BODY_STREAM
} sc_api_body;

typedef struct sc_api_reply {
  sc_http_head head;
  char etag[48];
  sc_api_body body;
  char fixed[SC_API_FIXED_MAX];
  uint32_t fixed_length;
  const char* borrowed;
  sc_api_pieces_function* pieces;
  sc_api_stream_function* stream;
  sc_api_end_function* end;
  void* state;
  uint32_t stage;
  uint64_t body_bytes_sent;
  union {
    void* pointer;
    uint64_t number;
    unsigned char bytes[SC_API_STATE_MAX];
  } scratch;
} sc_api_reply;

void* sc_api_reply_state(sc_api_reply* reply, size_t state_bytes);

void sc_api_reply_json(sc_api_reply* reply, int code, const char* printf_format,
                       ...);

void sc_api_reply_error(sc_api_reply* reply, int code, const char* message);

void sc_api_reply_bytes(sc_api_reply* reply, int code, const char* type,
                        const char* cache_or_null, const void* bytes, size_t n);

void sc_api_reply_not_modified(sc_api_reply* reply, const char* cache,
                               const char* etag);

void sc_api_reply_redirect(sc_api_reply* reply, const char* location);

void sc_api_reply_pieces(sc_api_reply* reply, int code, const char* type,
                         const char* cache, uint64_t length,
                         sc_api_pieces_function* pieces,
                         sc_api_end_function* end_or_null, void* state);

void sc_api_reply_borrowed(sc_api_reply* reply, int code, const char* type,
                           const char* cache,
                           const void* bytes_outliving_the_reply, size_t n);

void sc_api_reply_owned(sc_api_reply* reply, int code, const char* type,
                        const char* cache, void* bytes_released_at_the_end,
                        size_t n, void (*release)(void* bytes));

void sc_api_reply_stream(sc_api_reply* reply, int code, const char* type,
                         const char* cache, sc_api_stream_function* stream,
                         sc_api_end_function* end, void* state);

void sc_api_reply_set_etag(sc_api_reply* reply, const char* etag);

#define SC_API_PULL_NOTHING 0
#define SC_API_PULL_DONE (-2)
#define SC_API_PULL_FAILED (-1)

static inline int32_t sc_api_pulled_length_or_failed(size_t length) {
  if(length > INT32_MAX) return SC_API_PULL_FAILED;
  return (int32_t)length;
}

int32_t sc_api_reply_pull(sc_api_reply* reply, char* out, size_t capacity);

void sc_api_reply_end(sc_api_reply* reply);

#endif
