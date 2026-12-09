/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_WEBSOCKET_H
#define QX_CLI_WEBSOCKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define QX_CLI_WEBSOCKET_KEY_RANDOM_BYTES 16
#define QX_CLI_WEBSOCKET_KEY_TEXT_BYTES 25
#define QX_CLI_WEBSOCKET_ACCEPT_TEXT_BYTES 29
#define QX_CLI_WEBSOCKET_MASK_BYTES 4
#define QX_CLI_WEBSOCKET_HEAD_BYTES_MAX 14
#define QX_CLI_WEBSOCKET_CONTROL_PAYLOAD_MAX 125
#define QX_CLI_WEBSOCKET_CLOSE_REASON_BYTES \
  (QX_CLI_WEBSOCKET_CONTROL_PAYLOAD_MAX - 1)
#define QX_CLI_WEBSOCKET_REPLY_HEAD_BYTES_MAX 2048
#define QX_CLI_WEBSOCKET_MESSAGE_BYTES_MAX (16 * 1024 * 1024)

#define QX_CLI_WEBSOCKET_CLOSE_NORMAL 1000
#define QX_CLI_WEBSOCKET_CLOSE_PROTOCOL 1002
#define QX_CLI_WEBSOCKET_CLOSE_NO_CODE 1005
#define QX_CLI_WEBSOCKET_CLOSE_TOO_BIG 1009

typedef enum qx_cli_websocket_opcode {
  QX_CLI_WEBSOCKET_CONTINUATION = 0x0,
  QX_CLI_WEBSOCKET_TEXT = 0x1,
  QX_CLI_WEBSOCKET_BINARY = 0x2,
  QX_CLI_WEBSOCKET_CLOSE = 0x8,
  QX_CLI_WEBSOCKET_PING = 0x9,
  QX_CLI_WEBSOCKET_PONG = 0xA
} qx_cli_websocket_opcode;

typedef int32_t qx_cli_websocket_message_function(
  void* context, qx_cli_websocket_opcode opcode, const uint8_t* payload,
  size_t length, ft_err* error);

typedef enum qx_cli_websocket_part {
  QX_CLI_WEBSOCKET_PART_HEAD,
  QX_CLI_WEBSOCKET_PART_PAYLOAD,
  QX_CLI_WEBSOCKET_PART_CLOSED,
  QX_CLI_WEBSOCKET_PART_BROKEN
} qx_cli_websocket_part;

typedef struct qx_cli_websocket_reader {
  qx_cli_websocket_part part;
  uint8_t head[QX_CLI_WEBSOCKET_HEAD_BYTES_MAX];
  size_t head_length;
  bool is_final;
  qx_cli_websocket_opcode frame_opcode;
  uint64_t payload_bytes_left;
  uint8_t control[QX_CLI_WEBSOCKET_CONTROL_PAYLOAD_MAX];
  size_t control_length;
  qx_cli_websocket_opcode message_opcode;
  uint8_t* message;
  size_t message_length;
  size_t message_capacity;
  size_t message_bytes_max;
  uint16_t close_code;
  char close_reason[QX_CLI_WEBSOCKET_CLOSE_REASON_BYTES];
  uint16_t close_code_to_send;
  qx_cli_websocket_message_function* on_message;
  void* message_context;
} qx_cli_websocket_reader;

typedef enum qx_cli_websocket_progress {
  QX_CLI_WEBSOCKET_WANTS_MORE,
  QX_CLI_WEBSOCKET_CLOSED_BY_PEER,
  QX_CLI_WEBSOCKET_BROKEN
} qx_cli_websocket_progress;

void qx_cli_websocket_reader_begin(
  qx_cli_websocket_reader* reader, size_t message_bytes_max,
  qx_cli_websocket_message_function* on_message, void* message_context);

qx_cli_websocket_progress qx_cli_websocket_reader_feed(
  qx_cli_websocket_reader* reader, const uint8_t* bytes, size_t length,
  ft_err* error);

void qx_cli_websocket_reader_end(qx_cli_websocket_reader* reader);

int32_t qx_cli_websocket_frame(qx_cli_websocket_opcode opcode,
                               const uint8_t* payload, size_t length,
                               const uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES],
                               uint8_t* out, size_t capacity);

int32_t qx_cli_websocket_close_frame(
  uint16_t code, const uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES], uint8_t* out,
  size_t capacity);

int32_t qx_cli_websocket_key_text(
  const uint8_t random[QX_CLI_WEBSOCKET_KEY_RANDOM_BYTES],
  char key[QX_CLI_WEBSOCKET_KEY_TEXT_BYTES]);

int32_t qx_cli_websocket_accept_text(
  const char* key, char accept[QX_CLI_WEBSOCKET_ACCEPT_TEXT_BYTES]);

int32_t qx_cli_websocket_format_upgrade(const char* path, const char* authority,
                                        const char* key, char* out,
                                        size_t capacity);

bool qx_cli_websocket_is_reply_head_whole(const char* head, size_t length);

int32_t qx_cli_websocket_check_reply_head(const char* head,
                                          const char* expected_accept,
                                          ft_err* error);

#endif
