/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_WS_H
#define SC_WS_H

/* RFC 6455, as little as the data socket needs (data_socket.h): the
 * Upgrade's answer (Sec-WebSocket-Accept = base64(SHA-1(key + the
 * RFC's GUID)); SHA-1 from PSA and base64 from mbedTLS, the same calls
 * in 3.6 and 4.x), the server's frames (unmasked and whole: FIN set,
 * never fragmented; 7, 16 or 64-bit lengths) and the client's frames
 * read: masked, whole, at most SC_WS_UP_PAYLOAD_MAX bytes. No extensions
 * (no permessage-deflate), no subprotocol. No socket here and no heap:
 * the caller holds the buffers. */

#include <stddef.h>
#include <stdint.h>

/* the Sec-WebSocket-Accept text, NUL included (28 base64 characters) */
#define SC_WS_ACCEPT_TEXT 29
/* the 101 answer at its longest (129 bytes) */
#define SC_WS_REPLY_MAX 160
/* a frame's head at its longest: 2 bytes, a 64-bit length, a mask */
#define SC_WS_HEAD_MAX 14
/* a client frame's payload at its longest: the page's words are short
 * (spec rule 8: over 256 B is refused, close 1009) */
#define SC_WS_UP_PAYLOAD_MAX 256
/* the reader's bytes: a whole frame at its longest and the start of
 * the next */
#define SC_WS_UP_BUFFER (2 * (SC_WS_HEAD_MAX + SC_WS_UP_PAYLOAD_MAX))
/* a close frame at its longest: 2 bytes of head, 125 of payload (a
 * control frame's most) */
#define SC_WS_CLOSE_FRAME_MAX (2 + 125)

/* RFC 6455's close codes used here; 4000-4999 are the application's
 * (data_socket.h) */
#define SC_WS_CLOSE_NORMAL 1000
#define SC_WS_CLOSE_PROTOCOL 1002
#define SC_WS_CLOSE_UNSUPPORTED 1003
#define SC_WS_CLOSE_TOO_BIG 1009

/* A frame's kind: its opcode, as on the wire. */
typedef enum {
  SC_WS_TEXT = 0x1,
  SC_WS_BINARY = 0x2,
  SC_WS_CLOSE = 0x8,
  SC_WS_PING = 0x9,
  SC_WS_PONG = 0xA
} sc_ws_opcode;

/* The client's bytes as they came, not yet whole frames. */
typedef struct sc_ws_reader {
  /* the bytes received and not yet parsed, the oldest first */
  uint8_t bytes[SC_WS_UP_BUFFER];
  /* how many of them */
  size_t used;
} sc_ws_reader;

/* One whole client frame. */
typedef struct sc_ws_frame {
  /* its kind */
  sc_ws_opcode opcode;
  /* its payload unmasked, a NUL after it (a text frame reads as a
   * string) */
  uint8_t payload[SC_WS_UP_PAYLOAD_MAX + 1];
  /* the payload's bytes, the NUL not counted */
  size_t length;
} sc_ws_frame;

/* What sc_ws_parse found. */
typedef enum {
  /* one whole frame in *frame, its bytes gone from the reader */
  SC_WS_PARSE_FRAME,
  /* not a whole frame yet: receive more */
  SC_WS_PARSE_MORE,
  /* a payload over SC_WS_UP_PAYLOAD_MAX (close 1009) */
  SC_WS_PARSE_TOO_BIG,
  /* not a frame this server takes: unmasked, fragmented, a reserved
   * bit, an unknown opcode, a control frame over 125 bytes (1002) */
  SC_WS_PARSE_BAD
} sc_ws_parse_result;

/* PSA's crypto ready (SHA-1); safe to call again (tls_init calls it
 * too). Once at start, before any thread uses sc_ws_accept_key. 0, or -1. */
int32_t sc_ws_init(void);

/* The Sec-WebSocket-Accept for client_key (24 characters). 0, or -1:
 * not a key, or the hash failed. Uses PSA: ftwebd holds tls_lock. */
int32_t sc_ws_accept_key(const char* client_key,
                         char accept[SC_WS_ACCEPT_TEXT]);

/* The whole 101 answer for client_key into out (capacity bytes, a NUL
 * after it). Its length, or -1: not a key, or out too small. */
int32_t sc_ws_handshake_reply(const char* client_key, char* out,
                              size_t capacity);

/* A server frame's head (FIN set, unmasked) for a payload of length
 * bytes into head. Returns its bytes: 2, 4 or 10. */
size_t sc_ws_frame_head(sc_ws_opcode opcode, uint64_t length,
                        uint8_t head[SC_WS_HEAD_MAX]);

/* A whole close frame: code, then reason (cut to 123 bytes). Returns
 * its bytes. */
size_t sc_ws_close_frame(uint16_t code, const char* reason,
                         uint8_t out[SC_WS_CLOSE_FRAME_MAX]);

/* An empty reader. */
void sc_ws_reader_init(sc_ws_reader* reader);

/* Where received bytes go, and *room how many fit. */
uint8_t* sc_ws_reader_space(sc_ws_reader* reader, size_t* room);

/* count bytes were put at sc_ws_reader_space. */
void sc_ws_reader_add(sc_ws_reader* reader, size_t count);

/* The oldest whole frame off the reader into *frame. */
sc_ws_parse_result sc_ws_parse(sc_ws_reader* reader, sc_ws_frame* frame);

#endif
