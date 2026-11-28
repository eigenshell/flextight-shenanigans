/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's API on any platform (the Pico port, Part B): a reply. A handler
 * fills one (a status and a fixed body, a body in pieces, or a stream); the
 * transport pulls its bytes (the head first) whenever it can send, so a slow
 * peer holds nothing but the reply's place: the pull is the flow control. Pure
 * C99: no I/O, no heap. */
#ifndef SC_API_REPLY_H
#define SC_API_REPLY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_http.h"

/* a fixed body at its longest (a JSON answer, an error, a redirect's
 * Location) */
#define SC_API_FIXED_MAX 1024
/* a piece at its longest: what a pieces function is given at least */
#define SC_API_PIECE_MAX 3072
/* a pull's buffer at its least: a head, a piece and its chunk's frame */
#define SC_API_PULL_MIN (SC_API_PIECE_MAX + 512)
/* a pieces or stream function's state kept in the reply, at its
 * largest (sc_api_reply_state) */
#define SC_API_STATE_MAX 64

/* The next piece of a body into out (capacity >= SC_API_PIECE_MAX): its
 * length, 0 after the last, -1 failed (the connection closes). */
typedef int32_t sc_api_pieces_function(void* state, char* out, size_t capacity);

/* A stream's next bytes into out: their length, 0 nothing now (asked
 * again after a wake or a tick), -1 it ends (the connection closes). */
typedef int32_t sc_api_stream_function(void* state, char* out, size_t capacity);

/* The reply is done with its state (whole, failed, dropped, replaced):
 * a file closed, a buffer given back. Called once. */
typedef void sc_api_end_function(void* state);

typedef enum sc_api_body {
  SC_API_BODY_FIXED,
  SC_API_BODY_PIECES,
  SC_API_BODY_STREAM
} sc_api_body;

typedef struct sc_api_reply {
  /* the head: its strings point at the reply's own (etag, fixed) or at
   * constants; is_keep_alive the request's (set by the transport
   * before the handler), cleared by a reply that must close */
  sc_http_head head;
  char etag[48];
  sc_api_body body;
  char fixed[SC_API_FIXED_MAX];
  uint32_t fixed_length;
  sc_api_pieces_function* pieces;
  sc_api_stream_function* stream;
  sc_api_end_function* end;
  void* state;
  /* the pull: 0 the head next, 1 the body, 2 done; the body's bytes
   * sent (a fixed body's, or the pieces' against head.length) */
  uint32_t stage;
  uint64_t sent;
  /* a state of SC_API_STATE_MAX bytes at most, in the reply */
  union {
    void* pointer;
    uint64_t number;
    unsigned char bytes[SC_API_STATE_MAX];
  } scratch;
} sc_api_reply;

/* The reply's own room for a state of size bytes (<= SC_API_STATE_MAX,
 * else NULL), for the pieces or stream function a handler gives next. */
void* sc_api_reply_state(sc_api_reply* reply, size_t size);

/* JSON (printf's format): application/json, no-store. Too long for
 * SC_API_FIXED_MAX: a 500 instead. */
void sc_api_reply_json(sc_api_reply* reply, int code, const char* format, ...);

/* {"error": message}, the message escaped (cut to fit). */
void sc_api_reply_error(sc_api_reply* reply, int code, const char* message);

/* n bytes (n <= SC_API_FIXED_MAX, else a 500) of type, cache (NULL:
 * none). */
void sc_api_reply_bytes(sc_api_reply* reply, int code, const char* type,
                        const char* cache, const void* bytes, size_t n);

/* 304: the copy the browser holds (etag) is still the file's. */
void sc_api_reply_not_modified(sc_api_reply* reply, const char* cache,
                               const char* etag);

/* A redirect to location (301; too long: 400). */
void sc_api_reply_redirect(sc_api_reply* reply, const char* location);

/* A body of length bytes in pieces from pieces(state); SC_HTTP_NO_LENGTH
 * (unknown): chunked, the connection kept. end(state) once the reply is
 * done with it (NULL: nothing to end). A body that ends short of length,
 * or runs past it, fails the pull (the connection closes). */
void sc_api_reply_pieces(sc_api_reply* reply, int code, const char* type,
                         const char* cache, uint64_t length,
                         sc_api_pieces_function* pieces,
                         sc_api_end_function* end, void* state);

/* n bytes at bytes, kept by the caller until release(bytes) (NULL:
 * nothing to release; called once, whatever became of the reply). */
void sc_api_reply_memory(sc_api_reply* reply, int code, const char* type,
                         const char* cache, const void* bytes, size_t n,
                         void (*release)(void* bytes));

/* A stream (no length: it ends with the connection) from stream(state). */
void sc_api_reply_stream(sc_api_reply* reply, int code, const char* type,
                         const char* cache, sc_api_stream_function* stream,
                         sc_api_end_function* end, void* state);

/* The head's ETag (cut to the reply's etag). */
void sc_api_reply_set_etag(sc_api_reply* reply, const char* etag);

/* What a pull gives besides bytes. */
#define SC_API_PULL_NOTHING 0
#define SC_API_PULL_DONE (-2)
#define SC_API_PULL_FAILED (-1)

/* The reply's next bytes into out (capacity >= SC_API_PULL_MIN): the
 * head, and as much body after it as fits. Returns their length;
 * SC_API_PULL_NOTHING (a stream with nothing now); SC_API_PULL_DONE
 * (the reply is whole: the next request when head.is_keep_alive, else
 * close); SC_API_PULL_FAILED (close). A done or failed reply has ended
 * its state. */
int32_t sc_api_reply_pull(sc_api_reply* reply, char* out, size_t capacity);

/* The reply dropped (its connection gone): its state ended, if not yet. */
void sc_api_reply_end(sc_api_reply* reply);

#endif
