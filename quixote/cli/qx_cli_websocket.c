/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_websocket.h"

#include <mbedtls/base64.h>
#include <mbedtls/sha1.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ACCEPT_GUID_RFC_6455 "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
#define SHA1_BYTES 20
#define FINAL_BIT 0x80
#define RESERVED_BITS 0x70
#define OPCODE_BITS 0x0F
#define MASK_BIT 0x80
#define LENGTH_BITS 0x7F
#define LENGTH_IN_NEXT_2_BYTES 126
#define LENGTH_IN_NEXT_8_BYTES 127
#define LENGTH_64_TOP_BIT 0x80
#define SHORT_HEAD_BYTES 2
#define CLOSE_CODE_BYTES 2
#define FIRST_CONTROL_OPCODE 0x8
#define FIRST_MESSAGE_CAPACITY 4096
#define SWITCHING_PROTOCOLS 101
#define STATUS_LINE_PREFIX "HTTP/1.1 "
#define HEADER_VALUE_BYTES_MAX 256
#define STATUS_CODE_DIGITS 3
#define HEAD_END "\r\n\r\n"
#define HEAD_END_BYTES (sizeof HEAD_END - 1)

static bool is_control(qx_cli_websocket_opcode opcode) {
  return opcode >= FIRST_CONTROL_OPCODE;
}

static size_t extended_length_bytes(uint8_t second_byte) {
  switch(second_byte & LENGTH_BITS) {
    case LENGTH_IN_NEXT_2_BYTES:
      return 2;
    case LENGTH_IN_NEXT_8_BYTES:
      return 8;
    default:
      return 0;
  }
}

static size_t head_bytes_wanted(const qx_cli_websocket_reader* reader) {
  if(reader->head_length < SHORT_HEAD_BYTES) return SHORT_HEAD_BYTES;
  uint8_t second = reader->head[1];
  size_t mask = (second & MASK_BIT) != 0 ? QX_CLI_WEBSOCKET_MASK_BYTES : 0;
  return SHORT_HEAD_BYTES + extended_length_bytes(second) + mask;
}

static uint64_t payload_length_of_head(const qx_cli_websocket_reader* reader) {
  uint8_t second = reader->head[1];
  size_t extended = extended_length_bytes(second);
  if(extended == 0) return second & LENGTH_BITS;
  uint64_t length = 0;
  for(size_t index = 0; index < extended; index++) {
    length = (length << 8) | reader->head[SHORT_HEAD_BYTES + index];
  }
  return length;
}

static qx_cli_websocket_progress break_with(qx_cli_websocket_reader* reader,
                                            uint16_t close_code, ft_err* error,
                                            const char* why) {
  reader->part = QX_CLI_WEBSOCKET_PART_BROKEN;
  reader->close_code_to_send = close_code;
  ft_fail(error, "data socket: %s", why);
  return QX_CLI_WEBSOCKET_BROKEN;
}

static bool is_known_opcode(qx_cli_websocket_opcode opcode) {
  switch(opcode) {
    case QX_CLI_WEBSOCKET_CONTINUATION:
    case QX_CLI_WEBSOCKET_TEXT:
    case QX_CLI_WEBSOCKET_BINARY:
    case QX_CLI_WEBSOCKET_CLOSE:
    case QX_CLI_WEBSOCKET_PING:
    case QX_CLI_WEBSOCKET_PONG:
      return true;
  }
  return false;
}

static int32_t make_room_for_message(qx_cli_websocket_reader* reader,
                                     uint64_t more_bytes) {
  uint64_t needed = (uint64_t)reader->message_length + more_bytes;
  if(needed <= reader->message_capacity) return 0;
  size_t capacity = reader->message_capacity == 0 ? FIRST_MESSAGE_CAPACITY
                                                  : reader->message_capacity;
  while(capacity < needed) capacity *= 2;
  uint8_t* grown = realloc(reader->message, capacity);
  if(grown == NULL) return -1;
  reader->message = grown;
  reader->message_capacity = capacity;
  return 0;
}

static qx_cli_websocket_progress start_message_frame(
  qx_cli_websocket_reader* reader, uint64_t length, ft_err* error) {
  qx_cli_websocket_opcode opcode = reader->frame_opcode;
  bool is_message_open =
    reader->message_opcode != QX_CLI_WEBSOCKET_CONTINUATION;
  if(opcode == QX_CLI_WEBSOCKET_CONTINUATION && is_message_open == false) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                      "a continuation frame with no message begun");
  }
  if(opcode != QX_CLI_WEBSOCKET_CONTINUATION && is_message_open) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                      "a new message inside a fragmented one");
  }
  if(length > reader->message_bytes_max - reader->message_length) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_TOO_BIG, error,
                      "a message too big to take");
  }
  if(make_room_for_message(reader, length) != 0) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_TOO_BIG, error,
                      "out of memory for a message");
  }
  if(opcode != QX_CLI_WEBSOCKET_CONTINUATION) reader->message_opcode = opcode;
  return QX_CLI_WEBSOCKET_WANTS_MORE;
}

static qx_cli_websocket_progress read_close_payload(
  qx_cli_websocket_reader* reader, ft_err* error) {
  if(reader->control_length == 1) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                      "a close frame with half a code");
  }
  reader->close_code = QX_CLI_WEBSOCKET_CLOSE_NO_CODE;
  reader->close_reason[0] = '\0';
  if(reader->control_length >= CLOSE_CODE_BYTES) {
    reader->close_code =
      (uint16_t)((reader->control[0] << 8) | reader->control[1]);
    size_t reason_length = reader->control_length - CLOSE_CODE_BYTES;
    memcpy(reader->close_reason, reader->control + CLOSE_CODE_BYTES,
           reason_length);
    reader->close_reason[reason_length] = '\0';
  }
  reader->part = QX_CLI_WEBSOCKET_PART_CLOSED;
  return QX_CLI_WEBSOCKET_CLOSED_BY_PEER;
}

static qx_cli_websocket_progress hand_on(qx_cli_websocket_reader* reader,
                                         qx_cli_websocket_opcode opcode,
                                         const uint8_t* payload, size_t length,
                                         ft_err* error) {
  if(reader->on_message == NULL ||
     reader->on_message(reader->message_context, opcode, payload, length,
                        error) == 0) {
    return QX_CLI_WEBSOCKET_WANTS_MORE;
  }
  reader->part = QX_CLI_WEBSOCKET_PART_BROKEN;
  reader->close_code_to_send = QX_CLI_WEBSOCKET_CLOSE_NORMAL;
  return QX_CLI_WEBSOCKET_BROKEN;
}

static qx_cli_websocket_progress end_frame(qx_cli_websocket_reader* reader,
                                           ft_err* error) {
  reader->part = QX_CLI_WEBSOCKET_PART_HEAD;
  reader->head_length = 0;
  qx_cli_websocket_opcode opcode = reader->frame_opcode;
  if(opcode == QX_CLI_WEBSOCKET_CLOSE) return read_close_payload(reader, error);
  if(is_control(opcode)) {
    return hand_on(reader, opcode, reader->control, reader->control_length,
                   error);
  }
  if(reader->is_final == false) return QX_CLI_WEBSOCKET_WANTS_MORE;
  qx_cli_websocket_opcode message_opcode = reader->message_opcode;
  size_t message_length = reader->message_length;
  reader->message_opcode = QX_CLI_WEBSOCKET_CONTINUATION;
  reader->message_length = 0;
  return hand_on(reader, message_opcode, reader->message, message_length,
                 error);
}

static qx_cli_websocket_progress start_frame(qx_cli_websocket_reader* reader,
                                             ft_err* error) {
  uint8_t first = reader->head[0];
  uint8_t second = reader->head[1];
  reader->is_final = (first & FINAL_BIT) != 0;
  reader->frame_opcode = (qx_cli_websocket_opcode)(first & OPCODE_BITS);
  if((first & RESERVED_BITS) != 0) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                      "a frame with reserved bits set");
  }
  if((second & MASK_BIT) != 0) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                      "a masked frame from the server");
  }
  if(is_known_opcode(reader->frame_opcode) == false) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                      "a frame of an unknown kind");
  }
  if(extended_length_bytes(second) == 8 &&
     (reader->head[SHORT_HEAD_BYTES] & LENGTH_64_TOP_BIT) != 0) {
    return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                      "a frame length with its top bit set");
  }
  uint64_t length = payload_length_of_head(reader);
  if(is_control(reader->frame_opcode)) {
    if(reader->is_final == false ||
       length > QX_CLI_WEBSOCKET_CONTROL_PAYLOAD_MAX) {
      return break_with(reader, QX_CLI_WEBSOCKET_CLOSE_PROTOCOL, error,
                        "a fragmented or long control frame");
    }
    reader->control_length = 0;
  } else if(start_message_frame(reader, length, error) !=
            QX_CLI_WEBSOCKET_WANTS_MORE) {
    return QX_CLI_WEBSOCKET_BROKEN;
  }
  reader->payload_bytes_left = length;
  reader->part = QX_CLI_WEBSOCKET_PART_PAYLOAD;
  if(length == 0) return end_frame(reader, error);
  return QX_CLI_WEBSOCKET_WANTS_MORE;
}

static size_t take_payload(qx_cli_websocket_reader* reader,
                           const uint8_t* bytes, size_t length) {
  size_t taken = reader->payload_bytes_left < (uint64_t)length
                   ? (size_t)reader->payload_bytes_left
                   : length;
  if(is_control(reader->frame_opcode)) {
    memcpy(reader->control + reader->control_length, bytes, taken);
    reader->control_length += taken;
  } else {
    memcpy(reader->message + reader->message_length, bytes, taken);
    reader->message_length += taken;
  }
  reader->payload_bytes_left -= taken;
  return taken;
}

void qx_cli_websocket_reader_begin(
  qx_cli_websocket_reader* reader, size_t message_bytes_max,
  qx_cli_websocket_message_function* on_message, void* message_context) {
  memset(reader, 0, sizeof *reader);
  reader->part = QX_CLI_WEBSOCKET_PART_HEAD;
  reader->message_bytes_max = message_bytes_max;
  reader->on_message = on_message;
  reader->message_context = message_context;
}

qx_cli_websocket_progress qx_cli_websocket_reader_feed(
  qx_cli_websocket_reader* reader, const uint8_t* bytes, size_t length,
  ft_err* error) {
  size_t at = 0;
  while(at < length) {
    qx_cli_websocket_progress progress = QX_CLI_WEBSOCKET_WANTS_MORE;
    switch(reader->part) {
      case QX_CLI_WEBSOCKET_PART_CLOSED:
        return QX_CLI_WEBSOCKET_CLOSED_BY_PEER;
      case QX_CLI_WEBSOCKET_PART_BROKEN:
        return QX_CLI_WEBSOCKET_BROKEN;
      case QX_CLI_WEBSOCKET_PART_HEAD:
        reader->head[reader->head_length++] = bytes[at++];
        if(reader->head_length == head_bytes_wanted(reader)) {
          progress = start_frame(reader, error);
        }
        break;
      case QX_CLI_WEBSOCKET_PART_PAYLOAD:
        at += take_payload(reader, bytes + at, length - at);
        if(reader->payload_bytes_left == 0) progress = end_frame(reader, error);
        break;
    }
    if(progress != QX_CLI_WEBSOCKET_WANTS_MORE) return progress;
  }
  if(reader->part == QX_CLI_WEBSOCKET_PART_CLOSED) {
    return QX_CLI_WEBSOCKET_CLOSED_BY_PEER;
  }
  if(reader->part == QX_CLI_WEBSOCKET_PART_BROKEN) {
    return QX_CLI_WEBSOCKET_BROKEN;
  }
  return QX_CLI_WEBSOCKET_WANTS_MORE;
}

void qx_cli_websocket_reader_end(qx_cli_websocket_reader* reader) {
  free(reader->message);
  reader->message = NULL;
  reader->message_capacity = 0;
  reader->message_length = 0;
}

static size_t write_frame_head(qx_cli_websocket_opcode opcode, size_t length,
                               const uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES],
                               uint8_t head[QX_CLI_WEBSOCKET_HEAD_BYTES_MAX]) {
  size_t at = 0;
  head[at++] = (uint8_t)(FINAL_BIT | opcode);
  if(length < LENGTH_IN_NEXT_2_BYTES) {
    head[at++] = (uint8_t)(MASK_BIT | length);
  } else if(length <= UINT16_MAX) {
    head[at++] = MASK_BIT | LENGTH_IN_NEXT_2_BYTES;
    head[at++] = (uint8_t)(length >> 8);
    head[at++] = (uint8_t)length;
  } else {
    head[at++] = MASK_BIT | LENGTH_IN_NEXT_8_BYTES;
    for(int32_t shift = 56; shift >= 0; shift -= 8) {
      head[at++] = (uint8_t)((uint64_t)length >> shift);
    }
  }
  memcpy(head + at, mask, QX_CLI_WEBSOCKET_MASK_BYTES);
  return at + QX_CLI_WEBSOCKET_MASK_BYTES;
}

int32_t qx_cli_websocket_frame(qx_cli_websocket_opcode opcode,
                               const uint8_t* payload, size_t length,
                               const uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES],
                               uint8_t* out, size_t capacity) {
  uint8_t head[QX_CLI_WEBSOCKET_HEAD_BYTES_MAX];
  size_t head_length = write_frame_head(opcode, length, mask, head);
  if(head_length > capacity ||
     length > capacity - head_length ||
     head_length + length > INT32_MAX) {
    return -1;
  }
  memcpy(out, head, head_length);
  for(size_t index = 0; index < length; index++) {
    out[head_length + index] =
      payload[index] ^ mask[index % QX_CLI_WEBSOCKET_MASK_BYTES];
  }
  return (int32_t)(head_length + length);
}

int32_t qx_cli_websocket_close_frame(
  uint16_t code, const uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES], uint8_t* out,
  size_t capacity) {
  const uint8_t payload[CLOSE_CODE_BYTES] = {(uint8_t)(code >> 8),
                                             (uint8_t)code};
  return qx_cli_websocket_frame(QX_CLI_WEBSOCKET_CLOSE, payload, sizeof payload,
                                mask, out, capacity);
}

int32_t qx_cli_websocket_key_text(
  const uint8_t random[QX_CLI_WEBSOCKET_KEY_RANDOM_BYTES],
  char key[QX_CLI_WEBSOCKET_KEY_TEXT_BYTES]) {
  size_t written = 0;
  if(mbedtls_base64_encode((unsigned char*)key, QX_CLI_WEBSOCKET_KEY_TEXT_BYTES,
                           &written, random,
                           QX_CLI_WEBSOCKET_KEY_RANDOM_BYTES) != 0) {
    return -1;
  }
  return 0;
}

int32_t qx_cli_websocket_accept_text(
  const char* key, char accept[QX_CLI_WEBSOCKET_ACCEPT_TEXT_BYTES]) {
  char joined[QX_CLI_WEBSOCKET_KEY_TEXT_BYTES + sizeof ACCEPT_GUID_RFC_6455];
  int written =
    snprintf(joined, sizeof joined, "%s%s", key, ACCEPT_GUID_RFC_6455);
  if(written < 0 || (size_t)written >= sizeof joined) return -1;
  uint8_t digest[SHA1_BYTES];
  if(mbedtls_sha1((const unsigned char*)joined, (size_t)written, digest) != 0) {
    return -1;
  }
  size_t accept_length = 0;
  if(mbedtls_base64_encode((unsigned char*)accept,
                           QX_CLI_WEBSOCKET_ACCEPT_TEXT_BYTES, &accept_length,
                           digest, sizeof digest) != 0) {
    return -1;
  }
  return 0;
}

int32_t qx_cli_websocket_format_upgrade(const char* path, const char* authority,
                                        const char* key, char* out,
                                        size_t capacity) {
  int written = snprintf(out, capacity,
                         "GET %s HTTP/1.1\r\nHost: %s\r\n"
                         "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                         "Sec-WebSocket-Key: %s\r\n"
                         "Sec-WebSocket-Version: 13\r\n\r\n",
                         path, authority, key);
  if(written < 0 || (size_t)written >= capacity) return -1;
  return written;
}

bool qx_cli_websocket_is_reply_head_whole(const char* head, size_t length) {
  return length >= HEAD_END_BYTES &&
         memcmp(head + length - HEAD_END_BYTES, HEAD_END, HEAD_END_BYTES) == 0;
}

static char lower_case_of(char character) {
  if(character >= 'A' && character <= 'Z') return (char)(character - 'A' + 'a');
  return character;
}

static bool starts_with_ignoring_case(const char* text, const char* start) {
  for(; *start != '\0'; text++, start++) {
    if(lower_case_of(*text) != lower_case_of(*start)) return false;
  }
  return true;
}

static bool contains_ignoring_case(const char* text, const char* word) {
  for(; *text != '\0'; text++) {
    if(starts_with_ignoring_case(text, word)) return true;
  }
  return false;
}

static bool find_header_value(const char* head, const char* name, char* value,
                              size_t capacity) {
  size_t name_length = strlen(name);
  for(const char* line = strstr(head, "\r\n"); line != NULL;
      line = strstr(line + 2, "\r\n")) {
    const char* start = line + 2;
    if(starts_with_ignoring_case(start, name) == false ||
       start[name_length] != ':') {
      continue;
    }
    const char* at = start + name_length + 1;
    while(*at == ' ' || *at == '\t') at++;
    size_t length = strcspn(at, "\r\n");
    while(length > 0 && (at[length - 1] == ' ' || at[length - 1] == '\t')) {
      length--;
    }
    if(length >= capacity) return false;
    memcpy(value, at, length);
    value[length] = '\0';
    return true;
  }
  return false;
}

static int32_t status_code_of(const char* head) {
  size_t prefix = sizeof STATUS_LINE_PREFIX - 1;
  if(strncmp(head, STATUS_LINE_PREFIX, prefix) != 0) return -1;
  int32_t code = 0;
  for(size_t index = 0; index < STATUS_CODE_DIGITS; index++) {
    char digit = head[prefix + index];
    if(digit < '0' || digit > '9') return -1;
    code = code * 10 + (digit - '0');
  }
  return code;
}

int32_t qx_cli_websocket_check_reply_head(const char* head,
                                          const char* expected_accept,
                                          ft_err* error) {
  int32_t code = status_code_of(head);
  if(code != SWITCHING_PROTOCOLS) {
    return ft_fail(error, "data socket refused: %.*s",
                   (int)strcspn(head, "\r\n"), head);
  }
  char value[HEADER_VALUE_BYTES_MAX];
  if(find_header_value(head, "Upgrade", value, sizeof value) == false ||
     contains_ignoring_case(value, "websocket") == false) {
    return ft_fail(error, "data socket: no Upgrade: websocket in the reply");
  }
  if(find_header_value(head, "Connection", value, sizeof value) == false ||
     contains_ignoring_case(value, "upgrade") == false) {
    return ft_fail(error, "data socket: no Connection: Upgrade in the reply");
  }
  if(find_header_value(head, "Sec-WebSocket-Accept", value, sizeof value) ==
       false ||
     strcmp(value, expected_accept) != 0) {
    return ft_fail(error,
                   "data socket: the reply's Sec-WebSocket-Accept is "
                   "not the key's");
  }
  return 0;
}
