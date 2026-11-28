/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ws.h */
#include "sc_ws.h"

#include <mbedtls/base64.h>
#include <psa/crypto.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* RFC 6455 section 1.3: appended to the client's key before hashing */
static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
/* SHA-1's digest */
#define SHA1_BYTES 20
/* a client's key: 16 random bytes in base64 */
#define KEY_TEXT_LENGTH 24

/* the first byte: FIN, three reserved bits, the opcode */
#define FIN_BIT 0x80
#define RESERVED_BITS 0x70
#define OPCODE_BITS 0x0F
/* the second byte: MASK, then a 7-bit length; 126 says a 16-bit length
 * follows, 127 a 64-bit one */
#define MASK_BIT 0x80
#define LENGTH_BITS 0x7F
#define LENGTH_16 126
#define LENGTH_64 127
/* the 7-bit length's largest value that is the length itself */
#define LENGTH_7_MAX 125
/* a 16-bit length's largest */
#define LENGTH_16_MAX 0xFFFF
/* a control frame's payload at its longest */
#define CONTROL_PAYLOAD_MAX 125
/* a close frame's reason at its longest: the payload less the code */
#define CLOSE_REASON_MAX (CONTROL_PAYLOAD_MAX - 2)
#define MASK_BYTES 4

int32_t sc_ws_init(void) { return psa_crypto_init() == PSA_SUCCESS ? 0 : -1; }

int32_t sc_ws_accept_key(const char* client_key,
                         char accept[SC_WS_ACCEPT_TEXT]) {
  char joined[KEY_TEXT_LENGTH + sizeof GUID];
  uint8_t digest[SHA1_BYTES];
  size_t digest_length = 0;
  size_t written = 0;
  if(client_key == NULL || strlen(client_key) != KEY_TEXT_LENGTH) return -1;
  memcpy(joined, client_key, KEY_TEXT_LENGTH);
  /* sizeof GUID counts its NUL: joined is a string, hashed without it */
  memcpy(joined + KEY_TEXT_LENGTH, GUID, sizeof GUID);
  psa_status_t status = psa_hash_compute(PSA_ALG_SHA_1, (const uint8_t*)joined,
                                         KEY_TEXT_LENGTH + sizeof GUID - 1,
                                         digest, sizeof digest, &digest_length);
  if(status != PSA_SUCCESS) return -1;
  /* base64 writes its NUL too: SC_WS_ACCEPT_TEXT is 28 and the NUL */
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
    /* big-endian: the high byte first */
    head[2] = (uint8_t)(length >> 8);
    head[3] = (uint8_t)length;
    return 4;
  }
  head[1] = LENGTH_64;
  /* big-endian: byte i holds bits 63-8i down to 56-8i */
  for(int i = 0; i < 8; i++) head[2 + i] = (uint8_t)(length >> (56 - 8 * i));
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
      /* RFC 6455 5.2: the most significant bit must be 0 */
      if((bytes[2] & 0x80) != 0) return SC_WS_PARSE_BAD;
      length = 0;
      /* big-endian: shift in one byte at a time */
      for(int i = 0; i < 8; i++) length = (length << 8) | bytes[2 + i];
      at = 10;
      break;
    default:
      break;
  }
  if(opcode >= SC_WS_CLOSE && length > CONTROL_PAYLOAD_MAX)
    return SC_WS_PARSE_BAD;
  if(length > SC_WS_UP_PAYLOAD_MAX) return SC_WS_PARSE_TOO_BIG;
  /* safe: length <= SC_WS_UP_PAYLOAD_MAX */
  size_t payload_length = (size_t)length;
  size_t whole = at + MASK_BYTES + payload_length;
  if(used < whole) return SC_WS_PARSE_MORE;
  const uint8_t* mask = bytes + at;
  const uint8_t* payload = mask + MASK_BYTES;
  /* each payload byte XOR the mask's byte at its position modulo 4 */
  for(size_t i = 0; i < payload_length; i++) {
    frame->payload[i] = payload[i] ^ mask[i % MASK_BYTES];
  }
  frame->payload[payload_length] = 0;
  frame->length = payload_length;
  frame->opcode = (sc_ws_opcode)opcode;
  /* the frame's bytes gone: what came after it moves to the front */
  memmove(reader->bytes, reader->bytes + whole, used - whole);
  reader->used = used - whole;
  return SC_WS_PARSE_FRAME;
}
