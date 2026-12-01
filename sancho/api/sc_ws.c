/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_ws.h"

#include <mbedtls/base64.h>
#include <psa/crypto.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
#define SHA1_BYTES 20
#define KEY_TEXT_LENGTH 24
#define GUID_LENGTH (sizeof GUID - 1)

#define FIN_BIT 0x80
#define RESERVED_BITS 0x70
#define OPCODE_BITS 0x0F
#define MASK_BIT 0x80
#define LENGTH_BITS 0x7F
#define LENGTH_16 126
#define LENGTH_64 127
#define LENGTH_7_MAX 125
#define LENGTH_16_MAX 0xFFFF
#define CONTROL_PAYLOAD_MAX 125
#define CLOSE_CODE_BYTES 2
#define CLOSE_REASON_MAX (CONTROL_PAYLOAD_MAX - CLOSE_CODE_BYTES)
#define LENGTH_64_TOP_BIT 0x80
#define MASK_BYTES 4

static void write_big_endian16(uint8_t* at, uint64_t value) {
  at[0] = (uint8_t)(value >> 8);
  at[1] = (uint8_t)value;
}

static void write_big_endian64(uint8_t* at, uint64_t value) {
  for(int i = 0; i < 8; i++) at[i] = (uint8_t)(value >> (56 - 8 * i));
}

static uint64_t read_big_endian64(const uint8_t* at) {
  uint64_t value = 0;
  for(int i = 0; i < 8; i++) value = (value << 8) | at[i];
  return value;
}

int32_t sc_ws_init_crypto(void) {
  return psa_crypto_init() == PSA_SUCCESS ? 0 : -1;
}

int32_t sc_ws_accept_key(const char* client_key,
                         char accept[SC_WS_ACCEPT_TEXT]) {
  char joined[KEY_TEXT_LENGTH + GUID_LENGTH];
  uint8_t digest[SHA1_BYTES];
  size_t digest_length = 0;
  size_t written = 0;
  if(client_key == NULL || strlen(client_key) != KEY_TEXT_LENGTH) return -1;
  memcpy(joined, client_key, KEY_TEXT_LENGTH);
  memcpy(joined + KEY_TEXT_LENGTH, GUID, GUID_LENGTH);
  psa_status_t status =
    psa_hash_compute(PSA_ALG_SHA_1, (const uint8_t*)joined, sizeof joined,
                     digest, sizeof digest, &digest_length);
  if(status != PSA_SUCCESS) return -1;
  if(mbedtls_base64_encode((unsigned char*)accept, SC_WS_ACCEPT_TEXT, &written,
                           digest, digest_length) != 0) {
    return -1;
  }
  return 0;
}

int32_t sc_ws_handshake_reply(const char* client_key, char* out,
                              size_t capacity) {
  char accept[SC_WS_ACCEPT_TEXT];
  if(sc_ws_accept_key(client_key, accept) != 0) return -1;
  int length = snprintf(out, capacity,
                        "HTTP/1.1 101 Switching Protocols\r\n"
                        "Upgrade: websocket\r\n"
                        "Connection: Upgrade\r\n"
                        "Sec-WebSocket-Accept: %s\r\n\r\n",
                        accept);
  if(length < 0 || (size_t)length >= capacity) return -1;
  return length;
}

size_t sc_ws_frame_head(sc_ws_opcode opcode, uint64_t length,
                        uint8_t head[SC_WS_HEAD_MAX]) {
  head[0] = (uint8_t)(FIN_BIT | (uint8_t)opcode);
  if(length <= LENGTH_7_MAX) {
    head[1] = (uint8_t)length;
    return 2;
  }
  if(length <= LENGTH_16_MAX) {
    head[1] = LENGTH_16;
    write_big_endian16(head + 2, length);
    return 4;
  }
  head[1] = LENGTH_64;
  write_big_endian64(head + 2, length);
  return 10;
}

size_t sc_ws_close_frame(uint16_t code, const char* reason,
                         uint8_t out[SC_WS_CLOSE_FRAME_MAX]) {
  size_t reason_length = strlen(reason);
  if(reason_length > CLOSE_REASON_MAX) reason_length = CLOSE_REASON_MAX;
  size_t head_length = sc_ws_frame_head(SC_WS_CLOSE, 2 + reason_length, out);
  out[head_length] = (uint8_t)(code >> 8);
  out[head_length + 1] = (uint8_t)code;
  memcpy(out + head_length + 2, reason, reason_length);
  return head_length + 2 + reason_length;
}

void sc_ws_reader_init(sc_ws_reader* reader) { reader->used = 0; }

uint8_t* sc_ws_reader_space(sc_ws_reader* reader, size_t* room) {
  *room = sizeof reader->bytes - reader->used;
  return reader->bytes + reader->used;
}

void sc_ws_reader_add(sc_ws_reader* reader, size_t count) {
  reader->used += count;
}

static bool is_known_opcode(uint8_t opcode) {
  switch(opcode) {
    case SC_WS_TEXT:
    case SC_WS_BINARY:
    case SC_WS_CLOSE:
    case SC_WS_PING:
    case SC_WS_PONG:
      return true;
    default:
      return false;
  }
}

sc_ws_parse_result sc_ws_parse(sc_ws_reader* reader, sc_ws_frame* frame) {
  const uint8_t* bytes = reader->bytes;
  size_t used = reader->used;
  if(used < 2) return SC_WS_PARSE_MORE;
  if((bytes[0] & FIN_BIT) == 0 || (bytes[0] & RESERVED_BITS) != 0) {
    return SC_WS_PARSE_BAD;
  }
  uint8_t opcode = bytes[0] & OPCODE_BITS;
  if(is_known_opcode(opcode) == false) return SC_WS_PARSE_BAD;
  if((bytes[1] & MASK_BIT) == 0) return SC_WS_PARSE_BAD;
  uint64_t length = bytes[1] & LENGTH_BITS;
  size_t at = 2;
  switch(bytes[1] & LENGTH_BITS) {
    case LENGTH_16:
      if(used < 4) return SC_WS_PARSE_MORE;
      length = ((uint64_t)bytes[2] << 8) | bytes[3];
      at = 4;
      break;
    case LENGTH_64:
      if(used < 10) return SC_WS_PARSE_MORE;
      if((bytes[2] & LENGTH_64_TOP_BIT) != 0) return SC_WS_PARSE_BAD;
      length = read_big_endian64(bytes + 2);
      at = 10;
      break;
    default:
      break;
  }
  if(opcode >= SC_WS_CLOSE && length > CONTROL_PAYLOAD_MAX)
    return SC_WS_PARSE_BAD;
  if(length > SC_WS_UP_PAYLOAD_MAX) return SC_WS_PARSE_TOO_BIG;
  size_t payload_length = (size_t)length;
  size_t whole = at + MASK_BYTES + payload_length;
  if(used < whole) return SC_WS_PARSE_MORE;
  const uint8_t* mask = bytes + at;
  const uint8_t* payload = mask + MASK_BYTES;
  for(size_t i = 0; i < payload_length; i++) {
    frame->payload[i] = payload[i] ^ mask[i % MASK_BYTES];
  }
  frame->payload[payload_length] = 0;
  frame->length = payload_length;
  frame->opcode = (sc_ws_opcode)opcode;
  memmove(reader->bytes, reader->bytes + whole, used - whole);
  reader->used = used - whole;
  return SC_WS_PARSE_FRAME;
}
