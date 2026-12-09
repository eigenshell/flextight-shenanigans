/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_cli_websocket.h"
#include "test/ftest.h"

#define MESSAGES_KEPT 8
#define MESSAGE_BYTES 512
#define STREAM_BYTES 2048
#define SMALL_MESSAGE_MAX 64

typedef struct seen_message {
  qx_cli_websocket_opcode opcode;
  uint8_t payload[MESSAGE_BYTES];
  size_t length;
} seen_message;

typedef struct seen_messages {
  seen_message messages[MESSAGES_KEPT];
  int32_t count;
} seen_messages;

typedef struct server_stream {
  uint8_t bytes[STREAM_BYTES];
  size_t length;
} server_stream;

static int32_t keep_message(void* context, qx_cli_websocket_opcode opcode,
                            const uint8_t* payload, size_t length,
                            ft_err* error) {
  (void)error;
  seen_messages* seen = context;
  CHECK(seen->count < MESSAGES_KEPT);
  CHECK(length <= MESSAGE_BYTES);
  seen_message* kept = &seen->messages[seen->count++];
  kept->opcode = opcode;
  memcpy(kept->payload, payload, length);
  kept->length = length;
  return 0;
}

static void add_frame(server_stream* stream, uint8_t first, const void* payload,
                      size_t length) {
  uint8_t* at = stream->bytes + stream->length;
  size_t head = 2;
  at[0] = first;
  if(length < 126) {
    at[1] = (uint8_t)length;
  } else {
    at[1] = 126;
    at[2] = (uint8_t)(length >> 8);
    at[3] = (uint8_t)length;
    head = 4;
  }
  if(length > 0) memcpy(at + head, payload, length);
  stream->length += head + length;
}

static qx_cli_websocket_progress read_in_pieces(
  const server_stream* stream, size_t piece_bytes, size_t message_max,
  seen_messages* seen, qx_cli_websocket_reader* reader, ft_err* error) {
  memset(seen, 0, sizeof *seen);
  qx_cli_websocket_reader_begin(reader, message_max, keep_message, seen);
  qx_cli_websocket_progress progress = QX_CLI_WEBSOCKET_WANTS_MORE;
  for(size_t at = 0; at < stream->length; at += piece_bytes) {
    size_t left = stream->length - at;
    size_t piece = left < piece_bytes ? left : piece_bytes;
    progress =
      qx_cli_websocket_reader_feed(reader, stream->bytes + at, piece, error);
    if(progress != QX_CLI_WEBSOCKET_WANTS_MORE) break;
  }
  return progress;
}

static void the_scanners_stream(server_stream* stream) {
  memset(stream, 0, sizeof *stream);
  uint8_t record[300];
  for(size_t index = 0; index < sizeof record; index++) {
    record[index] = (uint8_t)(index * 7);
  }
  add_frame(stream, 0x82, record, sizeof record);
  add_frame(stream, 0x01, "hel", 3);
  add_frame(stream, 0x89, "beat", 4);
  add_frame(stream, 0x80, "lo", 2);
  add_frame(stream, 0x82, "", 0);
  uint8_t close[] = {0x10, 0x3A, 'g', 'o', 'n', 'e'};
  add_frame(stream, 0x88, close, sizeof close);
}

static void test_the_scanners_frames_read_alike_at_every_split(void) {
  server_stream stream;
  the_scanners_stream(&stream);
  for(size_t piece = 1; piece <= stream.length; piece++) {
    seen_messages seen;
    qx_cli_websocket_reader reader;
    ft_err error = {""};
    CHECK(read_in_pieces(&stream, piece, QX_CLI_WEBSOCKET_MESSAGE_BYTES_MAX,
                         &seen, &reader,
                         &error) == QX_CLI_WEBSOCKET_CLOSED_BY_PEER);
    CHECK(seen.count == 4);
    CHECK(seen.messages[0].opcode == QX_CLI_WEBSOCKET_BINARY);
    CHECK(seen.messages[0].length == 300);
    CHECK(seen.messages[0].payload[299] == (uint8_t)(299 * 7));
    CHECK(seen.messages[1].opcode == QX_CLI_WEBSOCKET_PING);
    CHECK(memcmp(seen.messages[1].payload, "beat", 4) == 0);
    CHECK(seen.messages[2].opcode == QX_CLI_WEBSOCKET_TEXT);
    CHECK(seen.messages[2].length == 5);
    CHECK(memcmp(seen.messages[2].payload, "hello", 5) == 0);
    CHECK(seen.messages[3].length == 0);
    CHECK(reader.close_code == 4154);
    CHECK(strcmp(reader.close_reason, "gone") == 0);
    qx_cli_websocket_reader_end(&reader);
  }
}

static uint16_t close_code_of(const uint8_t* payload, size_t length) {
  server_stream stream;
  memset(&stream, 0, sizeof stream);
  add_frame(&stream, 0x88, payload, length);
  seen_messages seen;
  qx_cli_websocket_reader reader;
  ft_err error = {""};
  qx_cli_websocket_progress progress =
    read_in_pieces(&stream, 1, SMALL_MESSAGE_MAX, &seen, &reader, &error);
  uint16_t code =
    progress == QX_CLI_WEBSOCKET_CLOSED_BY_PEER ? reader.close_code : 0;
  qx_cli_websocket_reader_end(&reader);
  return code;
}

static void test_close_codes_read_as_sent(void) {
  const uint8_t records_gone[] = {0x11, 0x3A};
  const uint8_t normal[] = {0x03, 0xE8, 'b', 'y', 'e'};
  const uint8_t one_byte[] = {0x11};
  CHECK(close_code_of(records_gone, sizeof records_gone) == 4410);
  CHECK(close_code_of(normal, sizeof normal) == 1000);
  CHECK(close_code_of(NULL, 0) == QX_CLI_WEBSOCKET_CLOSE_NO_CODE);
  CHECK(close_code_of(one_byte, sizeof one_byte) == 0);
}

static uint16_t refusal_of(const uint8_t* bytes, size_t length,
                           size_t message_max) {
  server_stream stream;
  memset(&stream, 0, sizeof stream);
  memcpy(stream.bytes, bytes, length);
  stream.length = length;
  seen_messages seen;
  qx_cli_websocket_reader reader;
  ft_err error = {""};
  qx_cli_websocket_progress progress =
    read_in_pieces(&stream, 1, message_max, &seen, &reader, &error);
  uint16_t code = 0;
  if(progress == QX_CLI_WEBSOCKET_BROKEN) {
    CHECK(error.message[0] != '\0');
    code = reader.close_code_to_send;
  }
  qx_cli_websocket_reader_end(&reader);
  return code;
}

static void test_frames_against_the_rules_break_the_socket(void) {
  const uint8_t masked[] = {0x82, 0x81, 1, 2, 3, 4, 'x'};
  const uint8_t reserved_bit[] = {0xC2, 0x00};
  const uint8_t unknown_opcode[] = {0x83, 0x00};
  const uint8_t fragmented_ping[] = {0x09, 0x00};
  const uint8_t continuation_first[] = {0x80, 0x00};
  const uint8_t text_in_a_message[] = {0x01, 0x01, 'a', 0x81, 0x01, 'b'};
  const uint8_t huge_length[] = {0x82, 0x7F, 0x80, 0, 0, 0, 0, 0, 0, 0};
  uint8_t long_ping[2 + 126] = {0x89, 126, 0, 126};
  CHECK(refusal_of(masked, sizeof masked, SMALL_MESSAGE_MAX) ==
        QX_CLI_WEBSOCKET_CLOSE_PROTOCOL);
  CHECK(refusal_of(reserved_bit, sizeof reserved_bit, SMALL_MESSAGE_MAX) ==
        QX_CLI_WEBSOCKET_CLOSE_PROTOCOL);
  CHECK(refusal_of(unknown_opcode, sizeof unknown_opcode, SMALL_MESSAGE_MAX) ==
        QX_CLI_WEBSOCKET_CLOSE_PROTOCOL);
  CHECK(refusal_of(fragmented_ping, sizeof fragmented_ping,
                   SMALL_MESSAGE_MAX) == QX_CLI_WEBSOCKET_CLOSE_PROTOCOL);
  CHECK(refusal_of(continuation_first, sizeof continuation_first,
                   SMALL_MESSAGE_MAX) == QX_CLI_WEBSOCKET_CLOSE_PROTOCOL);
  CHECK(refusal_of(text_in_a_message, sizeof text_in_a_message,
                   SMALL_MESSAGE_MAX) == QX_CLI_WEBSOCKET_CLOSE_PROTOCOL);
  CHECK(refusal_of(huge_length, sizeof huge_length, SMALL_MESSAGE_MAX) != 0);
  CHECK(refusal_of(long_ping, 4, SMALL_MESSAGE_MAX) ==
        QX_CLI_WEBSOCKET_CLOSE_PROTOCOL);
}

static void test_a_message_over_the_most_is_too_big(void) {
  server_stream stream;
  memset(&stream, 0, sizeof stream);
  uint8_t half[40] = {0};
  add_frame(&stream, 0x02, half, sizeof half);
  add_frame(&stream, 0x80, half, sizeof half);
  seen_messages seen;
  qx_cli_websocket_reader reader;
  ft_err error = {""};
  CHECK(read_in_pieces(&stream, 7, SMALL_MESSAGE_MAX, &seen, &reader, &error) ==
        QX_CLI_WEBSOCKET_BROKEN);
  CHECK(reader.close_code_to_send == QX_CLI_WEBSOCKET_CLOSE_TOO_BIG);
  CHECK(seen.count == 0);
  qx_cli_websocket_reader_end(&reader);
}

static void test_client_frames_are_masked(void) {
  const uint8_t mask[QX_CLI_WEBSOCKET_MASK_BYTES] = {0x37, 0xFA, 0x21, 0x3D};
  uint8_t out[300];
  int32_t length = qx_cli_websocket_frame(
    QX_CLI_WEBSOCKET_TEXT, (const uint8_t*)"Hello", 5, mask, out, sizeof out);
  const uint8_t rfc_example[] = {0x81, 0x85, 0x37, 0xFA, 0x21, 0x3D,
                                 0x7F, 0x9F, 0x4D, 0x51, 0x58};
  CHECK(length == (int32_t)sizeof rfc_example);
  CHECK(memcmp(out, rfc_example, sizeof rfc_example) == 0);
  uint8_t payload[200];
  memset(payload, 'a', sizeof payload);
  length = qx_cli_websocket_frame(QX_CLI_WEBSOCKET_BINARY, payload,
                                  sizeof payload, mask, out, sizeof out);
  CHECK(length == 2 + 2 + 4 + 200);
  CHECK(out[1] == (0x80 | 126) && out[2] == 0 && out[3] == 200);
  CHECK(out[8] == ('a' ^ 0x37) && out[9] == ('a' ^ 0xFA));
  CHECK(qx_cli_websocket_frame(QX_CLI_WEBSOCKET_BINARY, payload, sizeof payload,
                               mask, out, 100) == -1);
  length = qx_cli_websocket_close_frame(QX_CLI_WEBSOCKET_CLOSE_NORMAL, mask,
                                        out, sizeof out);
  CHECK(length == 2 + 4 + 2);
  CHECK(out[0] == 0x88 && out[1] == 0x82);
  CHECK((out[6] ^ 0x37) == 0x03 && (out[7] ^ 0xFA) == 0xE8);
}

static void test_the_handshake_follows_the_rfc(void) {
  char accept[QX_CLI_WEBSOCKET_ACCEPT_TEXT_BYTES];
  CHECK(qx_cli_websocket_accept_text("dGhlIHNhbXBsZSBub25jZQ==", accept) == 0);
  CHECK(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
  const uint8_t random[QX_CLI_WEBSOCKET_KEY_RANDOM_BYTES] = {
    't', 'h', 'e', ' ', 's', 'a', 'm', 'p',
    'l', 'e', ' ', 'n', 'o', 'n', 'c', 'e'};
  char key[QX_CLI_WEBSOCKET_KEY_TEXT_BYTES];
  CHECK(qx_cli_websocket_key_text(random, key) == 0);
  CHECK(strcmp(key, "dGhlIHNhbXBsZSBub25jZQ==") == 0);
  const char* good =
    "HTTP/1.1 101 Switching Protocols\r\nupgrade: WebSocket\r\n"
    "Connection: keep-alive, Upgrade\r\n"
    "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
  ft_err error = {""};
  CHECK(qx_cli_websocket_is_reply_head_whole(good, strlen(good)));
  CHECK(qx_cli_websocket_is_reply_head_whole(good, strlen(good) - 1) == false);
  CHECK(qx_cli_websocket_check_reply_head(good, accept, &error) == 0);
  const char* refused = "HTTP/1.1 403 Forbidden\r\n\r\n";
  CHECK(qx_cli_websocket_check_reply_head(refused, accept, &error) == -1);
  CHECK(strstr(error.message, "403") != NULL);
  const char* wrong_accept =
    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
    "Connection: Upgrade\r\nSec-WebSocket-Accept: AAAA\r\n\r\n";
  CHECK(qx_cli_websocket_check_reply_head(wrong_accept, accept, &error) == -1);
  char request[512];
  CHECK(qx_cli_websocket_format_upgrade("/api/data", "host:8443", key, request,
                                        sizeof request) > 0);
  CHECK(strstr(request, "GET /api/data HTTP/1.1\r\n") == request);
  CHECK(strstr(request, "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"));
  CHECK(strstr(request, "Sec-WebSocket-Version: 13\r\n"));
}

int main(void) {
  test_the_scanners_frames_read_alike_at_every_split();
  test_close_codes_read_as_sent();
  test_frames_against_the_rules_break_the_socket();
  test_a_message_over_the_most_is_too_big();
  test_client_frames_are_masked();
  test_the_handshake_follows_the_rfc();
  return TEST_DONE();
}
