/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_api_reply.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_body.h"
#include "sc_http.h"

static const char JSON[] = "application/json";
static const char NO_STORE[] = "no-store";

enum { STAGE_HEAD_NEXT, STAGE_BODY_NEXT, STAGE_DONE };

#define ERROR_BRACES_ROOM 16
#define JSON_QUOTES_LENGTH 2
#define ERROR_BRACES "{\"error\":}"
typedef char error_braces_fit_their_room
  [sizeof ERROR_BRACES - 1 <= ERROR_BRACES_ROOM ? 1 : -1];

#define CHUNK_SIZE_HEX_DIGITS_MAX 8
#define CHUNK_SIZE_LINE_MAX (CHUNK_SIZE_HEX_DIGITS_MAX + 2)
#define CHUNK_END_CRLF_LENGTH 2
static const char LAST_CHUNK[] = "0\r\n\r\n";
#define LAST_CHUNK_LENGTH (sizeof LAST_CHUNK - 1)

void sc_api_reply_end(sc_api_reply* reply) {
  sc_api_end_function* end = reply->end;
  reply->end = NULL;
  if(end != NULL) end(reply->state);
}

void* sc_api_reply_state(sc_api_reply* reply, size_t state_bytes) {
  if(state_bytes > SC_API_STATE_MAX) return NULL;
  sc_api_reply_end(reply);
  memset(reply->scratch.bytes, 0, SC_API_STATE_MAX);
  return reply->scratch.bytes;
}

static void begin(sc_api_reply* reply, int code, const char* type,
                  const char* cache, sc_api_body body) {
  bool is_keep_alive = reply->head.is_keep_alive;
  sc_api_reply_end(reply);
  memset(&reply->head, 0, sizeof reply->head);
  reply->head.code = code;
  reply->head.type = type;
  reply->head.cache = cache;
  reply->head.is_keep_alive = is_keep_alive;
  reply->etag[0] = 0;
  reply->body = body;
  reply->fixed_length = 0;
  reply->borrowed = NULL;
  reply->pieces = NULL;
  reply->stream = NULL;
  reply->state = NULL;
  reply->stage = STAGE_HEAD_NEXT;
  reply->body_bytes_sent = 0;
}

void sc_api_reply_bytes(sc_api_reply* reply, int code, const char* type,
                        const char* cache, const void* bytes, size_t n) {
  if(n > SC_API_FIXED_MAX) {
    sc_api_reply_error(reply, 500, "reply too long");
    return;
  }
  begin(reply, code, type, cache, SC_API_BODY_FIXED);
  memcpy(reply->fixed, bytes, n);
  reply->fixed_length = (uint32_t)n;
  reply->head.length = n;
}

void sc_api_reply_json(sc_api_reply* reply, int code, const char* printf_format,
                       ...) {
  char text[SC_API_FIXED_MAX];
  va_list arguments;
  va_start(arguments, printf_format);
  int written = vsnprintf(text, sizeof text, printf_format, arguments);
  va_end(arguments);
  if(written < 0 || (size_t)written >= sizeof text) {
    sc_api_reply_error(reply, 500, "reply too long");
    return;
  }
  sc_api_reply_bytes(reply, code, JSON, NO_STORE, text, (size_t)written);
}

void sc_api_reply_error(sc_api_reply* reply, int code, const char* message) {
  char escaped[SC_API_FIXED_MAX - ERROR_BRACES_ROOM];
  char cut[(sizeof escaped - JSON_QUOTES_LENGTH) /
           SC_BODY_ESCAPED_BYTES_PER_CHARACTER_MAX];
  snprintf(cut, sizeof cut, "%s", message);
  if(sc_body_write_string(cut, escaped, sizeof escaped) < 0) {
    snprintf(escaped, sizeof escaped, "\"error\"");
  }
  begin(reply, code, JSON, NO_STORE, SC_API_BODY_FIXED);
  int written =
    snprintf(reply->fixed, sizeof reply->fixed, "{\"error\":%s}", escaped);
  reply->fixed_length = (uint32_t)written;
  reply->head.length = (uint64_t)written;
}

void sc_api_reply_not_modified(sc_api_reply* reply, const char* cache,
                               const char* etag) {
  begin(reply, 304, NULL, cache, SC_API_BODY_FIXED);
  reply->head.length = SC_HTTP_NO_LENGTH;
  sc_api_reply_set_etag(reply, etag);
}

void sc_api_reply_redirect(sc_api_reply* reply, const char* location) {
  size_t n = strlen(location);
  if(n >= SC_API_FIXED_MAX) {
    sc_api_reply_error(reply, 400, "the address is too long to redirect");
    return;
  }
  begin(reply, 302, NULL, NULL, SC_API_BODY_FIXED);
  memcpy(reply->fixed, location, n + 1);
  reply->head.location = reply->fixed;
  reply->head.length = 0;
}

void sc_api_reply_pieces(sc_api_reply* reply, int code, const char* type,
                         const char* cache, uint64_t length,
                         sc_api_pieces_function* pieces,
                         sc_api_end_function* end, void* state) {
  begin(reply, code, type, cache, SC_API_BODY_PIECES);
  reply->head.length = length;
  reply->head.is_chunked = length == SC_HTTP_NO_LENGTH;
  reply->pieces = pieces;
  reply->end = end;
  reply->state = state;
}

typedef struct memory {
  const char* bytes;
  size_t length, at;
  void* owned;
  void (*release)(void* bytes);
} memory;

static int32_t next_memory(void* state, char* out, size_t capacity) {
  memory* m = state;
  size_t n = m->length - m->at;
  if(n > capacity) n = capacity;
  memcpy(out, m->bytes + m->at, n);
  m->at += n;
  return sc_api_pulled_length_or_failed(n);
}

static void release_owned_memory(void* state) {
  memory* m = state;
  m->release(m->owned);
}

void sc_api_reply_borrowed(sc_api_reply* reply, int code, const char* type,
                           const char* cache, const void* bytes, size_t n) {
  begin(reply, code, type, cache, SC_API_BODY_BORROWED);
  reply->borrowed = bytes;
  reply->head.length = n;
}

void sc_api_reply_owned(sc_api_reply* reply, int code, const char* type,
                        const char* cache, void* bytes, size_t n,
                        void (*release)(void* bytes)) {
  memory* m = sc_api_reply_state(reply, sizeof *m);
  m->bytes = bytes;
  m->length = n;
  m->owned = bytes;
  m->release = release;
  sc_api_reply_pieces(reply, code, type, cache, n, next_memory,
                      release_owned_memory, m);
}

void sc_api_reply_stream(sc_api_reply* reply, int code, const char* type,
                         const char* cache, sc_api_stream_function* stream,
                         sc_api_end_function* end, void* state) {
  begin(reply, code, type, cache, SC_API_BODY_STREAM);
  reply->head.length = SC_HTTP_NO_LENGTH;
  reply->head.is_keep_alive = false;
  reply->stream = stream;
  reply->end = end;
  reply->state = state;
}

void sc_api_reply_set_etag(sc_api_reply* reply, const char* etag) {
  snprintf(reply->etag, sizeof reply->etag, "%s", etag);
  reply->head.etag = reply->etag;
}

static void pull_as_much_as_fits(sc_api_reply* reply, const char* body,
                                 uint64_t body_length, char* out,
                                 size_t capacity, size_t* length) {
  uint64_t left = body_length - reply->body_bytes_sent;
  size_t room = capacity - *length;
  size_t n = left < room ? (size_t)left : room;
  memcpy(out + *length, body + reply->body_bytes_sent, n);
  *length += n;
  reply->body_bytes_sent += n;
  if(reply->body_bytes_sent == body_length) reply->stage = STAGE_DONE;
}

static int32_t pull_piece_as_chunk(sc_api_reply* reply, char* out, size_t room,
                                   size_t* length) {
  char* size_line_at = out + *length;
  char* piece_after_longest_size_line = size_line_at + CHUNK_SIZE_LINE_MAX;
  int32_t n = reply->pieces(
    reply->state, piece_after_longest_size_line,
    room - CHUNK_SIZE_LINE_MAX - CHUNK_END_CRLF_LENGTH - LAST_CHUNK_LENGTH);
  if(n <= 0) return n;
  char size_line[CHUNK_SIZE_LINE_MAX + 1];
  int k = snprintf(size_line, sizeof size_line, "%" PRIx32 "\r\n", (uint32_t)n);
  char* piece_at = size_line_at + k;
  memmove(piece_at, piece_after_longest_size_line, (size_t)n);
  memcpy(size_line_at, size_line, (size_t)k);
  memcpy(piece_at + n, "\r\n", CHUNK_END_CRLF_LENGTH);
  *length += (size_t)k + (size_t)n + CHUNK_END_CRLF_LENGTH;
  return n;
}

static int32_t pull_pieces(sc_api_reply* reply, char* out, size_t capacity,
                           size_t* length) {
  bool is_chunked = reply->head.is_chunked;
  size_t frame =
    is_chunked ? CHUNK_SIZE_LINE_MAX + CHUNK_END_CRLF_LENGTH + LAST_CHUNK_LENGTH
               : 0;
  while(capacity - *length >= SC_API_PIECE_MAX + frame) {
    size_t room = capacity - *length;
    int32_t n;
    if(is_chunked) {
      n = pull_piece_as_chunk(reply, out, room, length);
    } else {
      n = reply->pieces(reply->state, out + *length, room);
      if(n > 0) *length += (size_t)n;
    }
    if(n < 0) return -1;
    if(n == 0) {
      if(is_chunked) {
        memcpy(out + *length, LAST_CHUNK, LAST_CHUNK_LENGTH);
        *length += LAST_CHUNK_LENGTH;
      } else if(reply->body_bytes_sent != reply->head.length) {
        return -1;
      }
      reply->stage = STAGE_DONE;
      break;
    }
    reply->body_bytes_sent += (uint64_t)n;
    if(!is_chunked && reply->body_bytes_sent > reply->head.length) return -1;
  }
  return 0;
}

int32_t sc_api_reply_pull(sc_api_reply* reply, char* out, size_t capacity) {
  size_t length = 0;
  if(reply->stage == STAGE_DONE) return SC_API_PULL_DONE;
  if(reply->stage == STAGE_HEAD_NEXT) {
    int32_t n = sc_http_format_head(&reply->head, out, capacity);
    if(n < 0) {
      sc_api_reply_end(reply);
      return SC_API_PULL_FAILED;
    }
    length = (size_t)n;
    reply->stage = STAGE_BODY_NEXT;
  }
  int32_t failed = 0;
  switch(reply->body) {
    case SC_API_BODY_FIXED:
      pull_as_much_as_fits(reply, reply->fixed, reply->fixed_length, out,
                           capacity, &length);
      break;
    case SC_API_BODY_BORROWED:
      pull_as_much_as_fits(reply, reply->borrowed, reply->head.length, out,
                           capacity, &length);
      break;
    case SC_API_BODY_PIECES:
      failed = pull_pieces(reply, out, capacity, &length);
      break;
    case SC_API_BODY_STREAM: {
      if(length > 0) break;
      int32_t n = reply->stream(reply->state, out, capacity);
      if(n < 0) failed = -1;
      if(n > 0) length = (size_t)n;
      break;
    }
  }
  if(failed != 0) {
    sc_api_reply_end(reply);
    return SC_API_PULL_FAILED;
  }
  if(reply->stage == STAGE_DONE) sc_api_reply_end(reply);
  if(length > 0) return sc_api_pulled_length_or_failed(length);
  return reply->stage == STAGE_DONE ? SC_API_PULL_DONE : SC_API_PULL_NOTHING;
}
