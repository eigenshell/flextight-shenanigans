/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_cli_http.h"
#include "test/ftest.h"

#define BODY_BYTES_MAX 4096
#define REQUEST_BYTES 512

typedef struct collected {
  char bytes[BODY_BYTES_MAX];
  size_t length;
  int32_t pieces;
  bool is_refusing;
} collected;

static int32_t collect(void* context, const uint8_t* bytes, size_t length,
                       ft_err* error) {
  collected* body = context;
  if(body->is_refusing) return ft_fail(error, "refused by the reader");
  CHECK(body->length + length < sizeof body->bytes);
  memcpy(body->bytes + body->length, bytes, length);
  body->length += length;
  body->bytes[body->length] = '\0';
  body->pieces++;
  return 0;
}

static qx_cli_http_progress feed_in_pieces(qx_cli_http_reply_reader* reader,
                                           const char* text, size_t piece_bytes,
                                           size_t* used_total) {
  size_t length = strlen(text);
  qx_cli_http_progress progress = QX_CLI_HTTP_WANTS_MORE;
  *used_total = 0;
  for(size_t at = 0; at < length && progress == QX_CLI_HTTP_WANTS_MORE;) {
    size_t piece = length - at < piece_bytes ? length - at : piece_bytes;
    size_t used = 0;
    ft_err error = {""};
    progress = qx_cli_http_reply_reader_feed(reader, (const uint8_t*)text + at,
                                             piece, &used, &error);
    *used_total += used;
    at += piece;
  }
  return progress;
}

static void check_whole_reply_at_every_split(const char* reply,
                                             int32_t status_code,
                                             const char* body_text) {
  for(size_t piece_bytes = 1; piece_bytes <= strlen(reply); piece_bytes++) {
    collected body = {"", 0, 0, false};
    qx_cli_http_reply_reader reader;
    qx_cli_http_reply_reader_begin(&reader, collect, &body);
    size_t used = 0;
    CHECK(feed_in_pieces(&reader, reply, piece_bytes, &used) ==
          QX_CLI_HTTP_REPLY_WHOLE);
    CHECK(used == strlen(reply));
    CHECK(reader.status_code == status_code);
    CHECK(strcmp(body.bytes, body_text) == 0);
  }
}

static void test_a_reply_with_a_length_reads_whole_at_every_split(void) {
  check_whole_reply_at_every_split(
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Content-Length: 21\r\nConnection: keep-alive\r\n\r\n"
    "{\"version\":\"1.2.3\"}\r\n",
    200, "{\"version\":\"1.2.3\"}\r\n");
}

static void test_a_chunked_reply_is_joined_at_every_split(void) {
  check_whole_reply_at_every_split(
    "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
    "5\r\n{\"rev\r\nA;name=x\r\n\":3,\"tasks\r\n4\r\n\":[]\r\n1\r\n}\r\n"
    "0\r\nX-Trailer: kept\r\n\r\n",
    200, "{\"rev\":3,\"tasks\":[]}");
}

static void test_header_names_ignore_case_and_hex_takes_upper_case(void) {
  check_whole_reply_at_every_split(
    "HTTP/1.1 409 Conflict\r\ncontent-length:  16\r\n\r\n{\"error\":\"held\"}",
    409, "{\"error\":\"held\"}");
  check_whole_reply_at_every_split(
    "HTTP/1.1 200 OK\r\nTRANSFER-ENCODING: Chunked\r\n\r\n"
    "B\r\nhello world\r\n0\r\n\r\n",
    200, "hello world");
}

static void test_a_reply_without_length_runs_until_the_peer_closes(void) {
  collected body = {"", 0, 0, false};
  qx_cli_http_reply_reader reader;
  qx_cli_http_reply_reader_begin(&reader, collect, &body);
  size_t used = 0;
  CHECK(feed_in_pieces(&reader,
                       "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                       "Connection: close\r\n\r\nid: 1\n",
                       7, &used) == QX_CLI_HTTP_WANTS_MORE);
  CHECK(reader.does_the_server_close);
  CHECK(qx_cli_http_is_head_read(&reader));
  ft_err error = {""};
  CHECK(qx_cli_http_reply_reader_peer_closed(&reader, &error) ==
        QX_CLI_HTTP_REPLY_WHOLE);
  CHECK(strcmp(body.bytes, "id: 1\n") == 0);
}

static void test_no_content_and_interim_replies_carry_no_body(void) {
  check_whole_reply_at_every_split("HTTP/1.1 204 No Content\r\n\r\n", 204, "");
  check_whole_reply_at_every_split(
    "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n"
    "ok",
    200, "ok");
}

static void test_bytes_after_a_whole_reply_are_left_unused(void) {
  collected body = {"", 0, 0, false};
  qx_cli_http_reply_reader reader;
  qx_cli_http_reply_reader_begin(&reader, collect, &body);
  const char* two = "HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\naHTTP/1.1";
  size_t used = 0;
  ft_err error = {""};
  CHECK(qx_cli_http_reply_reader_feed(&reader, (const uint8_t*)two, strlen(two),
                                      &used,
                                      &error) == QX_CLI_HTTP_REPLY_WHOLE);
  CHECK(used == strlen(two) - strlen("HTTP/1.1"));
}

static qx_cli_http_progress progress_of_whole_text(const char* reply,
                                                   ft_err* error) {
  collected body = {"", 0, 0, false};
  qx_cli_http_reply_reader reader;
  qx_cli_http_reply_reader_begin(&reader, collect, &body);
  size_t used = 0;
  return qx_cli_http_reply_reader_feed(&reader, (const uint8_t*)reply,
                                       strlen(reply), &used, error);
}

static void test_broken_replies_say_why(void) {
  ft_err error = {""};
  CHECK(progress_of_whole_text("SSH-2.0-OpenSSH\r\n\r\n", &error) ==
        QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(strcmp(error.message, "not an HTTP/1.x reply") == 0);
  CHECK(progress_of_whole_text("HTTP/1.1 2x0 OK\r\n\r\n", &error) ==
        QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(progress_of_whole_text("HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n",
                               &error) == QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(progress_of_whole_text("HTTP/1.1 200 OK\r\nNoColon\r\n\r\n", &error) ==
        QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(progress_of_whole_text("HTTP/1.1 200 OK\r\nTransfer-Encoding: "
                               "chunked\r\n\r\nzz\r\n",
                               &error) == QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(strcmp(error.message, "a chunk size that is no hex number") == 0);
  CHECK(progress_of_whole_text("HTTP/1.1 200 OK\r\nTransfer-Encoding: "
                               "chunked\r\n\r\n1\r\nab\r\n",
                               &error) == QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(strcmp(error.message, "a chunk longer than its size") == 0);
  CHECK(progress_of_whole_text("HTTP/1.1 200 OK\r\nTransfer-Encoding: "
                               "chunked\r\n\r\n1000000000000000\r\n",
                               &error) == QX_CLI_HTTP_REPLY_BROKEN);
}

static void test_a_head_over_its_limit_is_refused(void) {
  char* huge = malloc(QX_CLI_HTTP_HEAD_BYTES_MAX + 64);
  CHECK(huge != NULL);
  strcpy(huge, "HTTP/1.1 200 OK\r\nX: ");
  size_t length = strlen(huge);
  memset(huge + length, 'a', QX_CLI_HTTP_HEAD_BYTES_MAX);
  huge[length + QX_CLI_HTTP_HEAD_BYTES_MAX] = '\0';
  ft_err error = {""};
  CHECK(progress_of_whole_text(huge, &error) == QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(strstr(error.message, "reply head over") != NULL);
  free(huge);
}

static void test_a_cut_reply_and_a_refusing_reader_are_broken(void) {
  collected body = {"", 0, 0, false};
  qx_cli_http_reply_reader reader;
  qx_cli_http_reply_reader_begin(&reader, collect, &body);
  size_t used = 0;
  ft_err error = {""};
  CHECK(feed_in_pieces(&reader,
                       "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nab", 3,
                       &used) == QX_CLI_HTTP_WANTS_MORE);
  CHECK(qx_cli_http_reply_reader_peer_closed(&reader, &error) ==
        QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(strcmp(error.message,
               "the connection closed in the middle of a reply") == 0);
  qx_cli_http_reply_reader_begin(&reader, collect, &body);
  CHECK(qx_cli_http_reply_reader_peer_closed(&reader, &error) ==
        QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(strcmp(error.message, "the connection closed before a reply") == 0);
  body.is_refusing = true;
  qx_cli_http_reply_reader_begin(&reader, collect, &body);
  const char* reply = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nab";
  CHECK(qx_cli_http_reply_reader_feed(&reader, (const uint8_t*)reply,
                                      strlen(reply), &used,
                                      &error) == QX_CLI_HTTP_REPLY_BROKEN);
  CHECK(strcmp(error.message, "refused by the reader") == 0);
}

static void test_a_request_carries_host_token_and_length(void) {
  char out[REQUEST_BYTES];
  qx_cli_http_request claim = {
    "POST", "/api/session?force=1", "127.0.0.1:8080", "", NULL, 0};
  int32_t length = qx_cli_http_format_request(&claim, out, sizeof out);
  CHECK(length > 0 && (size_t)length == strlen(out));
  CHECK(strcmp(out,
               "POST /api/session?force=1 HTTP/1.1\r\nHost: 127.0.0.1:8080\r\n"
               "Content-Length: 0\r\n\r\n") == 0);
  qx_cli_http_request stop = {"DELETE", "/api/tasks/3", "scanner.local",
                              "00ff",   "{}",           2};
  length = qx_cli_http_format_request(&stop, out, sizeof out);
  CHECK(length > 0);
  out[length] = '\0';
  CHECK(strcmp(out,
               "DELETE /api/tasks/3 HTTP/1.1\r\nHost: scanner.local\r\n"
               "X-Scanner-Token: 00ff\r\nContent-Length: 2\r\n\r\n{}") == 0);
  CHECK(qx_cli_http_format_request(&stop, out, 20) == -1);
}

int main(void) {
  test_a_reply_with_a_length_reads_whole_at_every_split();
  test_a_chunked_reply_is_joined_at_every_split();
  test_header_names_ignore_case_and_hex_takes_upper_case();
  test_a_reply_without_length_runs_until_the_peer_closes();
  test_no_content_and_interim_replies_carry_no_body();
  test_bytes_after_a_whole_reply_are_left_unused();
  test_broken_replies_say_why();
  test_a_head_over_its_limit_is_refused();
  test_a_cut_reply_and_a_refusing_reader_are_broken();
  test_a_request_carries_host_token_and_length();
  return TEST_DONE();
}
