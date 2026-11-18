/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_WS_H
#define FTWEBD_WS_H

/* RFC 6455, as little as the data socket needs (data_socket.h): the
 * Upgrade's answer (Sec-WebSocket-Accept = base64(SHA-1(key + the
 * RFC's GUID)); SHA-1 from PSA and base64 from mbedTLS, the same calls
 * in 3.6 and 4.x), the server's frames (unmasked and whole: FIN set,
 * never fragmented; 7, 16 or 64-bit lengths) and the client's frames
 * read: masked, whole, at most WS_UP_PAYLOAD_MAX bytes. No extensions
 * (no permessage-deflate), no subprotocol. No socket here and no heap:
 * the caller holds the buffers. */

#include <stddef.h>
#include <stdint.h>

/* the Sec-WebSocket-Accept text, NUL included (28 base64 characters) */
#define WS_ACCEPT_TEXT 29
/* the 101 answer at its longest (129 bytes) */
#define WS_REPLY_MAX 160
/* a frame's head at its longest: 2 bytes, a 64-bit length, a mask */
#define WS_HEAD_MAX 14
/* a client frame's payload at its longest: the page's words are short
 * (spec rule 8: over 256 B is refused, close 1009) */
#define WS_UP_PAYLOAD_MAX 256
/* the reader's bytes: a whole frame at its longest and the start of
 * the next */
#define WS_UP_BUFFER (2 * (WS_HEAD_MAX + WS_UP_PAYLOAD_MAX))
/* a close frame at its longest: 2 bytes of head, 125 of payload (a
 * control frame's most) */
#define WS_CLOSE_FRAME_MAX (2 + 125)

/* RFC 6455's close codes used here; 4000-4999 are the application's
 * (data_socket.h) */
#define WS_CLOSE_NORMAL 1000
#define WS_CLOSE_PROTOCOL 1002
#define WS_CLOSE_UNSUPPORTED 1003
#define WS_CLOSE_TOO_BIG 1009

/* A frame's kind: its opcode, as on the wire. */
typedef enum {
  WS_TEXT = 0x1,
  WS_BINARY = 0x2,
  WS_CLOSE = 0x8,
  WS_PING = 0x9,
  WS_PONG = 0xA
} ws_opcode;

/* The client's bytes as they came, not yet whole frames. */
typedef struct ws_reader {
  /* the bytes received and not yet parsed, the oldest first */
  uint8_t bytes[WS_UP_BUFFER];
  /* how many of them */
  size_t used;
} ws_reader;

/* One whole client frame. */
typedef struct ws_frame {
  /* its kind */
  ws_opcode opcode;
  /* its payload unmasked, a NUL after it (a text frame reads as a
   * string) */
  uint8_t payload[WS_UP_PAYLOAD_MAX + 1];
  /* the payload's bytes, the NUL not counted */
  size_t length;
} ws_frame;

/* What ws_parse found. */
typedef enum {
  /* one whole frame in *frame, its bytes gone from the reader */
  WS_PARSE_FRAME,
  /* not a whole frame yet: receive more */
  WS_PARSE_MORE,
  /* a payload over WS_UP_PAYLOAD_MAX (close 1009) */
  WS_PARSE_TOO_BIG,
  /* not a frame this server takes: unmasked, fragmented, a reserved
   * bit, an unknown opcode, a control frame over 125 bytes (1002) */
  WS_PARSE_BAD
} ws_parse_result;

/* PSA's crypto ready (SHA-1); safe to call again (tls_init calls it
 * too). Once at start, before any thread uses ws_accept_key. 0, or -1. */
int32_t ws_init(void);

/* The Sec-WebSocket-Accept for client_key (24 characters). 0, or -1:
 * not a key, or the hash failed. Uses PSA: ftwebd holds tls_lock. */
int32_t ws_accept_key(const char* client_key, char accept[WS_ACCEPT_TEXT]);

/* The whole 101 answer for client_key into out (capacity bytes, a NUL
 * after it). Its length, or -1: not a key, or out too small. */
int32_t ws_handshake_reply(const char* client_key, char* out,
                           size_t capacity);

/* A server frame's head (FIN set, unmasked) for a payload of length
 * bytes into head. Returns its bytes: 2, 4 or 10. */
size_t ws_frame_head(ws_opcode opcode, uint64_t length,
                     uint8_t head[WS_HEAD_MAX]);

/* A whole close frame: code, then reason (cut to 123 bytes). Returns
 * its bytes. */
size_t ws_close_frame(uint16_t code, const char* reason,
                      uint8_t out[WS_CLOSE_FRAME_MAX]);

/* An empty reader. */
void ws_reader_init(ws_reader* reader);

/* Where received bytes go, and *room how many fit. */
uint8_t* ws_reader_space(ws_reader* reader, size_t* room);

/* count bytes were put at ws_reader_space. */
void ws_reader_add(ws_reader* reader, size_t count);

/* The oldest whole frame off the reader into *frame. */
ws_parse_result ws_parse(ws_reader* reader, ws_frame* frame);

#endif
