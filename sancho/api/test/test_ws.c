/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_ws.h"
#include "test/ftest.h"

#define RFC_6455_SECTION_1_3_KEY "dGhlIHNhbXBsZSBub25jZQ=="
#define RFC_6455_SECTION_1_3_ACCEPT "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="

static void feed(sc_ws_reader* reader, const uint8_t* bytes, size_t count) {
  size_t room;
  uint8_t* space = sc_ws_reader_space(reader, &room);
  CHECK(count <= room);
  memcpy(space, bytes, count);
  sc_ws_reader_add(reader, count);
}

static size_t client_frame(uint8_t first, const uint8_t* payload, size_t length,
                           uint8_t* out) {
  static const uint8_t mask[4] = {0x37, 0xfa, 0x21, 0x3d};
  size_t at = 0;
  out[at++] = first;
  if(length < 126) {
    out[at++] = (uint8_t)(0x80 | length);
  } else {
    out[at++] = 0x80 | 126;
    out[at++] = (uint8_t)(length >> 8);
    out[at++] = (uint8_t)length;
  }
  memcpy(out + at, mask, sizeof mask);
  at += sizeof mask;
  for(size_t i = 0; i < length; i++) out[at + i] = payload[i] ^ mask[i % 4];
  return at + length;
}

static void expect(const uint8_t* bytes, size_t count,
                   sc_ws_parse_result result) {
  sc_ws_reader reader;
  sc_ws_frame frame;
  sc_ws_reader_init(&reader);
  feed(&reader, bytes, count);
  CHECK(sc_ws_parse(&reader, &frame) == result);
}

static void test_accept_key(void) {
  char accept[SC_WS_ACCEPT_TEXT];
  CHECK(sc_ws_accept_key(RFC_6455_SECTION_1_3_KEY, accept) == 0);
  CHECK(strcmp(accept, RFC_6455_SECTION_1_3_ACCEPT) == 0);
}

static void test_a_key_not_24_characters_is_refused(void) {
  char accept[SC_WS_ACCEPT_TEXT];
  CHECK(sc_ws_accept_key("", accept) == -1);
  CHECK(sc_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ", accept) == -1);
}

static void test_handshake_reply(void) {
  static const char want[] =
    "HTTP/1.1 101 Switching Protocols\r\n"
    "Upgrade: websocket\r\n"
    "Connection: Upgrade\r\n"
    "Sec-WebSocket-Accept: " RFC_6455_SECTION_1_3_ACCEPT "\r\n\r\n";
  char reply[SC_WS_REPLY_MAX];
  int32_t length =
    sc_ws_handshake_reply(RFC_6455_SECTION_1_3_KEY, reply, sizeof reply);
  CHECK(length == (int32_t)(sizeof want - 1));
  CHECK(memcmp(reply, want, sizeof want - 1) == 0);
}

static void test_a_handshake_reply_without_room_is_refused_not_cut(void) {
  char reply[SC_WS_REPLY_MAX];
  CHECK(sc_ws_handshake_reply(RFC_6455_SECTION_1_3_KEY, reply, 40) == -1);
  CHECK(sc_ws_handshake_reply("short", reply, sizeof reply) == -1);
}

static void test_frame_heads(void) {
  uint8_t head[SC_WS_HEAD_MAX];
  CHECK(sc_ws_frame_head(SC_WS_TEXT, 5, head) == 2);
  CHECK(head[0] == 0x81 && head[1] == 0x05);
  CHECK(sc_ws_frame_head(SC_WS_BINARY, 125, head) == 2 && head[1] == 125);
  CHECK(sc_ws_frame_head(SC_WS_BINARY, 126, head) == 4);
  CHECK(head[0] == 0x82 && head[1] == 0x7E);
  CHECK(head[2] == 0x00 && head[3] == 0x7E);
  CHECK(sc_ws_frame_head(SC_WS_BINARY, 65535, head) == 4);
  CHECK(head[2] == 0xFF && head[3] == 0xFF);
  static const uint8_t big[] = {0x82, 0x7F, 0, 0, 0, 0, 0, 1, 0, 0};
  CHECK(sc_ws_frame_head(SC_WS_BINARY, 65536, head) == sizeof big);
  CHECK(memcmp(head, big, sizeof big) == 0);
  CHECK(sc_ws_frame_head(SC_WS_PING, 0, head) == 2);
  CHECK(head[0] == 0x89 && head[1] == 0x00);
}

static void test_rfc_6455_section_5_7_256_bytes_in_one_unmasked_binary_frame(
  void) {
  uint8_t head[SC_WS_HEAD_MAX];
  CHECK(sc_ws_frame_head(SC_WS_BINARY, 256, head) == 4);
  CHECK(head[0] == 0x82);
  CHECK(head[1] == 0x7E && head[2] == 0x01 && head[3] == 0x00);
}

static void test_init_crypto_again_is_fine(void) {
  CHECK(sc_ws_init_crypto() == 0);
  CHECK(sc_ws_init_crypto() == 0);
}

static void test_close_frame(void) {
  uint8_t frame[SC_WS_CLOSE_FRAME_MAX];
  static const uint8_t gone[] = {0x88, 0x06, 0x11, 0x3A, 'g', 'o', 'n', 'e'};
  CHECK(sc_ws_close_frame(4410, "gone", frame) == sizeof gone);
  CHECK(memcmp(frame, gone, sizeof gone) == 0);
}

static void test_a_close_reason_is_cut_to_a_125_byte_payload(void) {
  uint8_t frame[SC_WS_CLOSE_FRAME_MAX];
  char longer[300];
  memset(longer, 'x', sizeof longer - 1);
  longer[sizeof longer - 1] = 0;
  CHECK(sc_ws_close_frame(1000, longer, frame) == 2 + 125);
  CHECK(frame[1] == 125);
}

static void test_rfc_hello_is_more_until_its_last_byte(void) {
  static const uint8_t rfc_6455_section_5_7_masked_hello[] = {
    0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
  const uint8_t* hello = rfc_6455_section_5_7_masked_hello;
  size_t hello_length = sizeof rfc_6455_section_5_7_masked_hello;
  sc_ws_reader reader;
  sc_ws_frame frame;
  sc_ws_reader_init(&reader);
  for(size_t i = 0; i + 1 < hello_length; i++) {
    feed(&reader, hello + i, 1);
    CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_MORE);
  }
  feed(&reader, hello + hello_length - 1, 1);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_FRAME);
  CHECK(frame.opcode == SC_WS_TEXT && frame.length == 5);
  CHECK(strcmp((const char*)frame.payload, "Hello") == 0);
  CHECK(reader.used == 0);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_MORE);
}

static void test_parse_two_and_the_longest(void) {
  uint8_t bytes[2 * SC_WS_UP_BUFFER], payload[SC_WS_UP_PAYLOAD_MAX];
  sc_ws_reader reader;
  sc_ws_frame frame;
  sc_ws_reader_init(&reader);
  size_t first = client_frame(0x81, (const uint8_t*)"ack 3 17", 8, bytes);
  memset(payload, 'a', sizeof payload);
  size_t second = client_frame(0x81, payload, sizeof payload, bytes + first);
  feed(&reader, bytes, SC_WS_UP_BUFFER);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_FRAME);
  CHECK(strcmp((const char*)frame.payload, "ack 3 17") == 0);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_MORE);
  feed(&reader, bytes + SC_WS_UP_BUFFER, first + second - SC_WS_UP_BUFFER);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_FRAME);
  CHECK(frame.length == SC_WS_UP_PAYLOAD_MAX);
  CHECK(frame.payload[255] == 'a' && frame.payload[256] == 0);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_MORE);
}

static void test_control_frames(void) {
  uint8_t bytes[32];
  sc_ws_reader reader;
  sc_ws_frame frame;
  sc_ws_reader_init(&reader);
  size_t length = client_frame(0x89, (const uint8_t*)"hi", 2, bytes);
  length += client_frame(0x8A, (const uint8_t*)"", 0, bytes + length);
  static const uint8_t normal[] = {0x03, 0xE8};
  length += client_frame(0x88, normal, sizeof normal, bytes + length);
  feed(&reader, bytes, length);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_FRAME);
  CHECK(frame.opcode == SC_WS_PING && frame.length == 2);
  CHECK(memcmp(frame.payload, "hi", 2) == 0);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_FRAME);
  CHECK(frame.opcode == SC_WS_PONG && frame.length == 0);
  CHECK(sc_ws_parse(&reader, &frame) == SC_WS_PARSE_FRAME);
  CHECK(frame.opcode == SC_WS_CLOSE && frame.length == 2);
  CHECK(frame.payload[0] == 0x03 && frame.payload[1] == 0xE8);
}

static void test_an_unmasked_client_frame_is_refused(void) {
  static const uint8_t unmasked[] = {0x81, 0x05, 'H', 'e', 'l', 'l', 'o'};
  expect(unmasked, sizeof unmasked, SC_WS_PARSE_BAD);
}

static void test_a_fragment_and_a_continuation_are_refused(void) {
  uint8_t frame[32];
  size_t length = client_frame(0x01, (const uint8_t*)"Hel", 3, frame);
  expect(frame, length, SC_WS_PARSE_BAD);
  length = client_frame(0x80, (const uint8_t*)"lo", 2, frame);
  expect(frame, length, SC_WS_PARSE_BAD);
}

static void test_a_reserved_bit_or_an_unknown_opcode_is_refused(void) {
  uint8_t frame[32];
  size_t length = client_frame(0xC1, (const uint8_t*)"x", 1, frame);
  expect(frame, length, SC_WS_PARSE_BAD);
  length = client_frame(0x83, (const uint8_t*)"x", 1, frame);
  expect(frame, length, SC_WS_PARSE_BAD);
}

static void test_over_256_bytes_is_too_big_from_the_head_alone(void) {
  static const uint8_t long16[] = {0x81, 0xFE, 0x01, 0x01};
  expect(long16, sizeof long16, SC_WS_PARSE_TOO_BIG);
  static const uint8_t long64[] = {0x82, 0xFF, 0, 0, 0, 0, 0, 1, 0, 0};
  expect(long64, sizeof long64, SC_WS_PARSE_TOO_BIG);
}

static void test_a_64_bit_length_with_its_top_bit_set_is_refused(void) {
  static const uint8_t top[] = {0x82, 0xFF, 0x80, 0, 0, 0, 0, 0, 0, 1};
  expect(top, sizeof top, SC_WS_PARSE_BAD);
}

static void test_a_control_frame_over_125_bytes_is_refused(void) {
  static const uint8_t ping[] = {0x89, 0xFE, 0x00, 0x7E};
  expect(ping, sizeof ping, SC_WS_PARSE_BAD);
}

int main(void) {
  CHECK(sc_ws_init_crypto() == 0);
  test_accept_key();
  test_a_key_not_24_characters_is_refused();
  test_handshake_reply();
  test_a_handshake_reply_without_room_is_refused_not_cut();
  test_frame_heads();
  test_rfc_6455_section_5_7_256_bytes_in_one_unmasked_binary_frame();
  test_init_crypto_again_is_fine();
  test_close_frame();
  test_a_close_reason_is_cut_to_a_125_byte_payload();
  test_rfc_hello_is_more_until_its_last_byte();
  test_parse_two_and_the_longest();
  test_control_frames();
  test_an_unmasked_client_frame_is_refused();
  test_a_fragment_and_a_continuation_are_refused();
  test_a_reserved_bit_or_an_unknown_opcode_is_refused();
  test_over_256_bytes_is_too_big_from_the_head_alone();
  test_a_64_bit_length_with_its_top_bit_set_is_refused();
  test_a_control_frame_over_125_bytes_is_refused();
  return TEST_DONE();
}
