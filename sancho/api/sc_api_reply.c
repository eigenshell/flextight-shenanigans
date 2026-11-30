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

/* a chunk's size line at its longest ("%x\r\n": 8 hex digits), its CRLF
 * after, and the last chunk */
#define CHUNK_HEAD 10
#define CHUNK_TAIL 2
static const char LAST_CHUNK[] = "0\r\n\r\n";
#define LAST_CHUNK_LENGTH (sizeof LAST_CHUNK - 1)

void sc_api_reply_end(sc_api_reply* reply) {
  sc_api_end_function* end = reply->end;
  reply->end = NULL;
  if(end != NULL) end(reply->state);
}

void* sc_api_reply_state(sc_api_reply* reply, size_t size) {
  if(size > SC_API_STATE_MAX) return NULL;
  /* the state there before is ended first: the room is reused */
  sc_api_reply_end(reply);
  memset(reply->scratch.bytes, 0, SC_API_STATE_MAX);
  return reply->scratch.bytes;
}

/* the reply emptied for a new head, the state before it ended (not the
 * scratch: a state the handler just put there is the new reply's); its
 * keep-alive (the request's, set by the transport) kept */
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
  reply->pieces = NULL;
  reply->stream = NULL;
  reply->state = NULL;
  reply->stage = 0;
  reply->sent = 0;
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

void sc_api_reply_json(sc_api_reply* reply, int code, const char* format, ...) {
  char text[SC_API_FIXED_MAX];
  va_list arguments;
  va_start(arguments, format);
  int written = vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  if(written < 0 || (size_t)written >= sizeof text) {
    sc_api_reply_error(reply, 500, "reply too long");
    return;
  }
  sc_api_reply_bytes(reply, code, JSON, NO_STORE, text, (size_t)written);
}

void sc_api_reply_error(sc_api_reply* reply, int code, const char* message) {
  /* the message cut, then escaped at its longest (six bytes a
   * character, the quotes), leaving room for the braces */
  char escaped[SC_API_FIXED_MAX - 16];
  char cut[(sizeof escaped - 2) / 6];
  snprintf(cut, sizeof cut, "%s", message);
  if(sc_body_write_string(cut, escaped, sizeof escaped) < 0) {
    snprintf(escaped, sizeof escaped, "\"error\"");
  }
  begin(reply, code, JSON, NO_STORE, SC_API_BODY_FIXED);
  int written =
    snprintf(reply->fixed, sizeof reply->fixed, "{\"error\":%s}", escaped);
  /* cannot be cut: escaped is shorter than fixed by more than the
   * braces */
  reply->fixed_length = (uint32_t)written;
  reply->head.length = (uint64_t)written;
}

void sc_api_reply_not_modified(sc_api_reply* reply, const char* cache,
                               const char* etag) {
  begin(reply, 304, NULL, cache, SC_API_BODY_FIXED);
  /* no Content-Length: a 304 has no body, and its length would have to
   * be the file's */
  reply->head.length = SC_HTTP_NO_LENGTH;
  sc_api_reply_set_etag(reply, etag);
}

void sc_api_reply_redirect(sc_api_reply* reply, const char* location) {
  size_t n = strlen(location);
  if(n >= SC_API_FIXED_MAX) {
    sc_api_reply_error(reply, 400, "the address is too long to redirect");
    return;
  }
  begin(reply, 301, NULL, NULL, SC_API_BODY_FIXED);
  /* the Location kept in fixed; the body (fixed_length) is empty */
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
  void (*release)(void* bytes);
} memory;

static int32_t next_memory(void* state, char* out, size_t capacity) {
  memory* m = state;
  size_t n = m->length - m->at;
  if(n > capacity) n = capacity;
  memcpy(out, m->bytes + m->at, n);
  m->at += n;
  /* safe: n <= capacity, which a pull keeps far below 2 GB */
  return (int32_t)n;
}

static void end_memory(void* state) {
  memory* m = state;
  /* cast: the caller's bytes, given back as they were given */
  if(m->release != NULL) m->release((void*)m->bytes);
}

void sc_api_reply_memory(sc_api_reply* reply, int code, const char* type,
                         const char* cache, const void* bytes, size_t n,
                         void (*release)(void* bytes)) {
  memory* m = sc_api_reply_state(reply, sizeof *m);
  m->bytes = bytes;
  m->length = n;
  m->release = release;
  sc_api_reply_pieces(reply, code, type, cache, n, next_memory, end_memory, m);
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

/* as much of the fixed body as fits after out[*length] */
static void pull_fixed(sc_api_reply* reply, char* out, size_t capacity,
                       size_t* length) {
  uint64_t left = reply->fixed_length - reply->sent;
  size_t room = capacity - *length;
  size_t n = left < room ? (size_t)left : room;
  memcpy(out + *length, reply->fixed + reply->sent, n);
  *length += n;
  reply->sent += n;
  if(reply->sent == reply->fixed_length) reply->stage = 2;
}

/* one piece framed as a chunk at out[*length]: its size line, the piece
 * (written after the longest size line, moved down), its CRLF */
static int32_t pull_chunk(sc_api_reply* reply, char* out, size_t room,
                          size_t* length) {
  char* at = out + *length;
  int32_t n = reply->pieces(reply->state, at + CHUNK_HEAD,
                            room - CHUNK_HEAD - CHUNK_TAIL - LAST_CHUNK_LENGTH);
  if(n <= 0) return n;
  char size[CHUNK_HEAD + 1];
  int k = snprintf(size, sizeof size, "%" PRIx32 "\r\n", (uint32_t)n);
  memmove(at + k, at + CHUNK_HEAD, (size_t)n);
  memcpy(at, size, (size_t)k);
  memcpy(at + k + n, "\r\n", CHUNK_TAIL);
  *length += (size_t)k + (size_t)n + CHUNK_TAIL;
  return n;
}

/* pieces after out[*length] while a whole one (and its frame) fits; -1
 * failed */
static int32_t pull_pieces(sc_api_reply* reply, char* out, size_t capacity,
                           size_t* length) {
  bool is_chunked = reply->head.is_chunked;
  size_t frame = is_chunked ? CHUNK_HEAD + CHUNK_TAIL + LAST_CHUNK_LENGTH : 0;
  while(capacity - *length >= SC_API_PIECE_MAX + frame) {
    size_t room = capacity - *length;
    int32_t n;
    if(is_chunked) {
      n = pull_chunk(reply, out, room, length);
    } else {
      n = reply->pieces(reply->state, out + *length, room);
      if(n > 0) *length += (size_t)n;
    }
    if(n < 0) return -1;
    if(n == 0) {
      /* the end: a known length must have been met */
      if(is_chunked) {
        memcpy(out + *length, LAST_CHUNK, LAST_CHUNK_LENGTH);
        *length += LAST_CHUNK_LENGTH;
      } else if(reply->sent != reply->head.length) {
        return -1;
      }
      reply->stage = 2;
      break;
    }
    reply->sent += (uint64_t)n;
    if(!is_chunked && reply->sent > reply->head.length) return -1;
  }
  return 0;
}

int32_t sc_api_reply_pull(sc_api_reply* reply, char* out, size_t capacity) {
  size_t length = 0;
  if(reply->stage == 2) return SC_API_PULL_DONE;
  if(reply->stage == 0) {
    int32_t n = sc_http_format_head(&reply->head, out, capacity);
    if(n < 0) {
      sc_api_reply_end(reply);
      return SC_API_PULL_FAILED;
    }
    length = (size_t)n;
    reply->stage = 1;
  }
  int32_t failed = 0;
  switch(reply->body) {
    case SC_API_BODY_FIXED:
      pull_fixed(reply, out, capacity, &length);
      break;
    case SC_API_BODY_PIECES:
      failed = pull_pieces(reply, out, capacity, &length);
      break;
    case SC_API_BODY_STREAM: {
      /* the head goes alone: a stream's first bytes may be a while */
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
  if(reply->stage == 2) sc_api_reply_end(reply);
  if(length > 0) return (int32_t)length;
  return reply->stage == 2 ? SC_API_PULL_DONE : SC_API_PULL_NOTHING;
}
