/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_WS_H
#define SC_WS_H

#include <stddef.h>
#include <stdint.h>

#define SC_WS_ACCEPT_LENGTH 28
#define SC_WS_ACCEPT_TEXT (SC_WS_ACCEPT_LENGTH + 1)
#define SC_WS_REPLY_MAX 160
#define SC_WS_SHORT_HEAD_BYTES 2
#define SC_WS_LENGTH_64_BYTES 8
#define SC_WS_MASK_BYTES 4
#define SC_WS_HEAD_MAX \
  (SC_WS_SHORT_HEAD_BYTES + SC_WS_LENGTH_64_BYTES + SC_WS_MASK_BYTES)
#define SC_WS_UP_PAYLOAD_MAX 256
#define SC_WS_UP_BUFFER (2 * (SC_WS_HEAD_MAX + SC_WS_UP_PAYLOAD_MAX))
#define SC_WS_CONTROL_PAYLOAD_MAX 125
#define SC_WS_CLOSE_FRAME_MAX \
  (SC_WS_SHORT_HEAD_BYTES + SC_WS_CONTROL_PAYLOAD_MAX)

#define SC_WS_CLOSE_NORMAL 1000
#define SC_WS_CLOSE_PROTOCOL 1002
#define SC_WS_CLOSE_UNSUPPORTED 1003
#define SC_WS_CLOSE_TOO_BIG 1009

typedef enum {
  SC_WS_TEXT = 0x1,
  SC_WS_BINARY = 0x2,
  SC_WS_CLOSE = 0x8,
  SC_WS_PING = 0x9,
  SC_WS_PONG = 0xA
} sc_ws_opcode;

typedef struct sc_ws_reader {
  uint8_t bytes[SC_WS_UP_BUFFER];
  size_t used;
} sc_ws_reader;

typedef struct sc_ws_frame {
  sc_ws_opcode opcode;
  uint8_t payload[SC_WS_UP_PAYLOAD_MAX + 1];
  size_t length;
} sc_ws_frame;

typedef enum {
  SC_WS_PARSE_FRAME,
  SC_WS_PARSE_MORE,
  SC_WS_PARSE_TOO_BIG,
  SC_WS_PARSE_BAD
} sc_ws_parse_result;

int32_t sc_ws_init_crypto(void);

/* The Sec-WebSocket-Accept for client_key (24 characters). 0, or -1:
 * not a key, or the hash failed. Uses PSA: ftwebd holds tls_lock. */
int32_t sc_ws_accept_key(const char* client_key,
                         char accept[SC_WS_ACCEPT_TEXT]);

int32_t sc_ws_handshake_reply(const char* client_key, char* out,
                              size_t capacity);

size_t sc_ws_frame_head(sc_ws_opcode opcode, uint64_t length,
                        uint8_t head[SC_WS_HEAD_MAX]);

size_t sc_ws_close_frame(uint16_t code, const char* reason,
                         uint8_t out[SC_WS_CLOSE_FRAME_MAX]);

void sc_ws_reader_init(sc_ws_reader* reader);

uint8_t* sc_ws_reader_space(sc_ws_reader* reader, size_t* room);

void sc_ws_reader_add(sc_ws_reader* reader, size_t count);

sc_ws_parse_result sc_ws_parse(sc_ws_reader* reader, sc_ws_frame* frame);

#endif
