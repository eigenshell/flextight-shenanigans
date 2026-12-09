/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_http.h"

#include <stdio.h>
#include <string.h>

#define STATUS_LINE_PREFIX "HTTP/1."
#define STATUS_CODE_DIGITS 3
#define STATUS_CODE_AT (sizeof STATUS_LINE_PREFIX - 1 + 2)
#define HTTP_CONTINUE 100
#define HTTP_FIRST_FINAL_CODE 200
#define HTTP_NO_CONTENT 204
#define HTTP_NOT_MODIFIED 304
#define HEX_DIGITS_A_CHUNK_SIZE_MAY_HAVE 15
#define DECIMAL_DIGITS_A_LENGTH_MAY_HAVE 18

static char lower_case_of(char character) {
  if(character >= 'A' && character <= 'Z') return (char)(character - 'A' + 'a');
  return character;
}

static bool is_same_text_ignoring_case(const char* a, const char* b) {
  for(; *a != '\0' && *b != '\0'; a++, b++) {
    if(lower_case_of(*a) != lower_case_of(*b)) return false;
  }
  return *a == *b;
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static int32_t value_of_hex_digit_or_minus_one(char character) {
  if(is_digit(character)) return character - '0';
  char lower = lower_case_of(character);
  if(lower >= 'a' && lower <= 'f') return lower - 'a' + 10;
  return -1;
}

static char* trim_spaces(char* text) {
  while(*text == ' ' || *text == '\t') text++;
  size_t length = strlen(text);
  while(length > 0 && (text[length - 1] == ' ' ||
                       text[length - 1] == '\t' ||
                       text[length - 1] == '\r')) {
    text[--length] = '\0';
  }
  return text;
}

static bool read_decimal_length(const char* text, uint64_t* length) {
  size_t digits = strlen(text);
  if(digits == 0 || digits > DECIMAL_DIGITS_A_LENGTH_MAY_HAVE) return false;
  uint64_t value = 0;
  for(size_t index = 0; index < digits; index++) {
    if(is_digit(text[index]) == false) return false;
    value = value * 10 + (uint64_t)(text[index] - '0');
  }
  *length = value;
  return true;
}

static int32_t read_status_line(qx_cli_http_reply_reader* reader,
                                const char* line, ft_err* error) {
  if(strncmp(line, STATUS_LINE_PREFIX, sizeof STATUS_LINE_PREFIX - 1) != 0 ||
     strlen(line) < STATUS_CODE_AT + STATUS_CODE_DIGITS) {
    return ft_fail(error, "not an HTTP/1.x reply");
  }
  int32_t code = 0;
  for(size_t index = 0; index < STATUS_CODE_DIGITS; index++) {
    char digit = line[STATUS_CODE_AT + index];
    if(is_digit(digit) == false) return ft_fail(error, "no status code");
    code = code * 10 + (digit - '0');
  }
  reader->status_code = code;
  return 0;
}

static int32_t read_header_line(qx_cli_http_reply_reader* reader, char* line,
                                ft_err* error) {
  char* colon = strchr(line, ':');
  if(colon == NULL) return ft_fail(error, "a header line without a colon");
  *colon = '\0';
  char* name = trim_spaces(line);
  char* value = trim_spaces(colon + 1);
  if(is_same_text_ignoring_case(name, "Content-Length")) {
    if(read_decimal_length(value, &reader->content_length) == false) {
      return ft_fail(error, "a Content-Length that is no number");
    }
    reader->has_content_length = true;
  } else if(is_same_text_ignoring_case(name, "Transfer-Encoding")) {
    reader->is_chunked = is_same_text_ignoring_case(value, "chunked");
  } else if(is_same_text_ignoring_case(name, "Connection")) {
    reader->does_the_server_close = is_same_text_ignoring_case(value, "close");
  }
  return 0;
}

static int32_t read_head(qx_cli_http_reply_reader* reader, ft_err* error) {
  reader->head[reader->head_length] = '\0';
  char* line = reader->head;
  bool is_status_line = true;
  while(*line != '\0') {
    char* end = strchr(line, '\n');
    if(end == NULL) break;
    *end = '\0';
    if(line[0] != '\0' && line[0] != '\r') {
      int32_t result = is_status_line ? read_status_line(reader, line, error)
                                      : read_header_line(reader, line, error);
      if(result != 0) return -1;
      is_status_line = false;
    }
    line = end + 1;
  }
  if(is_status_line) return ft_fail(error, "an empty reply head");
  return 0;
}

static bool is_head_whole(const qx_cli_http_reply_reader* reader) {
  const char* head = reader->head;
  size_t length = reader->head_length;
  if(length >= 2 && head[length - 1] == '\n' && head[length - 2] == '\n') {
    return true;
  }
  return length >= 4 && memcmp(head + length - 4, "\r\n\r\n", 4) == 0;
}

static qx_cli_http_part first_body_part(
  const qx_cli_http_reply_reader* reader) {
  if(reader->status_code == HTTP_NO_CONTENT ||
     reader->status_code == HTTP_NOT_MODIFIED) {
    return QX_CLI_HTTP_PART_NONE_LEFT;
  }
  if(reader->is_chunked) return QX_CLI_HTTP_PART_CHUNK_SIZE_LINE;
  if(reader->has_content_length) {
    return reader->content_length == 0 ? QX_CLI_HTTP_PART_NONE_LEFT
                                       : QX_CLI_HTTP_PART_BODY_OF_KNOWN_LENGTH;
  }
  return QX_CLI_HTTP_PART_BODY_UNTIL_CLOSE;
}

static void forget_the_interim_reply(qx_cli_http_reply_reader* reader) {
  qx_cli_http_body_function* on_body = reader->on_body;
  void* body_context = reader->body_context;
  qx_cli_http_reply_reader_begin(reader, on_body, body_context);
}

static int32_t take_head_byte(qx_cli_http_reply_reader* reader, uint8_t byte,
                              ft_err* error) {
  if(reader->head_length + 1 >= sizeof reader->head) {
    return ft_fail(error, "a reply head over %d bytes",
                   QX_CLI_HTTP_HEAD_BYTES_MAX);
  }
  reader->head[reader->head_length++] = (char)byte;
  if(is_head_whole(reader) == false) return 0;
  if(read_head(reader, error) != 0) return -1;
  if(reader->status_code >= HTTP_CONTINUE &&
     reader->status_code < HTTP_FIRST_FINAL_CODE) {
    forget_the_interim_reply(reader);
    return 0;
  }
  reader->part = first_body_part(reader);
  reader->body_bytes_left = reader->content_length;
  return 0;
}

static bool take_line_byte(qx_cli_http_reply_reader* reader, uint8_t byte) {
  if(byte == '\n') {
    reader->line[reader->line_length < sizeof reader->line
                   ? reader->line_length
                   : sizeof reader->line - 1] = '\0';
    return true;
  }
  if(reader->line_length + 1 < sizeof reader->line) {
    reader->line[reader->line_length] = (char)byte;
  }
  reader->line_length++;
  return false;
}

static bool is_line_empty(const qx_cli_http_reply_reader* reader) {
  return reader->line_length == 0 ||
         (reader->line_length == 1 && reader->line[0] == '\r');
}

static int32_t read_chunk_size(qx_cli_http_reply_reader* reader,
                               ft_err* error) {
  if(reader->line_length + 1 >= sizeof reader->line) {
    return ft_fail(error, "a chunk size line over %d bytes",
                   QX_CLI_HTTP_CHUNK_LINE_BYTES_MAX);
  }
  uint64_t size = 0;
  size_t digits = 0;
  for(const char* at = reader->line; *at != '\0' && *at != ';' && *at != '\r';
      at++) {
    int32_t value = value_of_hex_digit_or_minus_one(*at);
    if(value < 0 || digits == HEX_DIGITS_A_CHUNK_SIZE_MAY_HAVE) {
      return ft_fail(error, "a chunk size that is no hex number");
    }
    size = size * 16 + (uint64_t)value;
    digits++;
  }
  if(digits == 0) return ft_fail(error, "a chunk without a size");
  reader->body_bytes_left = size;
  reader->part =
    size == 0 ? QX_CLI_HTTP_PART_TRAILER_LINE : QX_CLI_HTTP_PART_CHUNK_DATA;
  return 0;
}

static int32_t take_line_part_byte(qx_cli_http_reply_reader* reader,
                                   uint8_t byte, ft_err* error) {
  if(take_line_byte(reader, byte) == false) return 0;
  int32_t result = 0;
  switch(reader->part) {
    case QX_CLI_HTTP_PART_CHUNK_SIZE_LINE:
      result = read_chunk_size(reader, error);
      break;
    case QX_CLI_HTTP_PART_CHUNK_DATA_END:
      if(is_line_empty(reader) == false) {
        result = ft_fail(error, "a chunk longer than its size");
      }
      reader->part = QX_CLI_HTTP_PART_CHUNK_SIZE_LINE;
      break;
    case QX_CLI_HTTP_PART_TRAILER_LINE:
      if(is_line_empty(reader)) reader->part = QX_CLI_HTTP_PART_NONE_LEFT;
      break;
    case QX_CLI_HTTP_PART_HEAD:
    case QX_CLI_HTTP_PART_BODY_OF_KNOWN_LENGTH:
    case QX_CLI_HTTP_PART_BODY_UNTIL_CLOSE:
    case QX_CLI_HTTP_PART_CHUNK_DATA:
    case QX_CLI_HTTP_PART_NONE_LEFT:
      break;
  }
  reader->line_length = 0;
  return result;
}

static int32_t hand_on_body(qx_cli_http_reply_reader* reader,
                            const uint8_t* bytes, size_t length,
                            ft_err* error) {
  if(length == 0 || reader->on_body == NULL) return 0;
  return reader->on_body(reader->body_context, bytes, length, error);
}

static size_t smaller_of(uint64_t a, size_t b) {
  return a < (uint64_t)b ? (size_t)a : b;
}

void qx_cli_http_reply_reader_begin(qx_cli_http_reply_reader* reader,
                                    qx_cli_http_body_function* on_body,
                                    void* body_context) {
  memset(reader, 0, sizeof *reader);
  reader->part = QX_CLI_HTTP_PART_HEAD;
  reader->on_body = on_body;
  reader->body_context = body_context;
}

qx_cli_http_progress qx_cli_http_reply_reader_feed(
  qx_cli_http_reply_reader* reader, const uint8_t* bytes, size_t length,
  size_t* used_bytes, ft_err* error) {
  size_t at = 0;
  int32_t result = 0;
  while(
    at < length && result == 0 && reader->part != QX_CLI_HTTP_PART_NONE_LEFT) {
    size_t left = length - at;
    size_t taken = 1;
    switch(reader->part) {
      case QX_CLI_HTTP_PART_HEAD:
        result = take_head_byte(reader, bytes[at], error);
        break;
      case QX_CLI_HTTP_PART_BODY_UNTIL_CLOSE:
        taken = left;
        result = hand_on_body(reader, bytes + at, taken, error);
        break;
      case QX_CLI_HTTP_PART_BODY_OF_KNOWN_LENGTH:
      case QX_CLI_HTTP_PART_CHUNK_DATA:
        taken = smaller_of(reader->body_bytes_left, left);
        result = hand_on_body(reader, bytes + at, taken, error);
        reader->body_bytes_left -= taken;
        if(reader->body_bytes_left == 0) {
          reader->part = reader->part == QX_CLI_HTTP_PART_CHUNK_DATA
                           ? QX_CLI_HTTP_PART_CHUNK_DATA_END
                           : QX_CLI_HTTP_PART_NONE_LEFT;
        }
        break;
      case QX_CLI_HTTP_PART_CHUNK_SIZE_LINE:
      case QX_CLI_HTTP_PART_CHUNK_DATA_END:
      case QX_CLI_HTTP_PART_TRAILER_LINE:
        result = take_line_part_byte(reader, bytes[at], error);
        break;
      case QX_CLI_HTTP_PART_NONE_LEFT:
        break;
    }
    at += taken;
  }
  *used_bytes = at;
  if(result != 0) return QX_CLI_HTTP_REPLY_BROKEN;
  if(reader->part == QX_CLI_HTTP_PART_NONE_LEFT) return QX_CLI_HTTP_REPLY_WHOLE;
  return QX_CLI_HTTP_WANTS_MORE;
}

qx_cli_http_progress qx_cli_http_reply_reader_peer_closed(
  qx_cli_http_reply_reader* reader, ft_err* error) {
  if(reader->part == QX_CLI_HTTP_PART_BODY_UNTIL_CLOSE ||
     reader->part == QX_CLI_HTTP_PART_NONE_LEFT) {
    reader->part = QX_CLI_HTTP_PART_NONE_LEFT;
    return QX_CLI_HTTP_REPLY_WHOLE;
  }
  ft_fail(error,
          reader->part == QX_CLI_HTTP_PART_HEAD && reader->head_length == 0
            ? "the connection closed before a reply"
            : "the connection closed in the middle of a reply");
  return QX_CLI_HTTP_REPLY_BROKEN;
}

bool qx_cli_http_is_head_read(const qx_cli_http_reply_reader* reader) {
  return reader->part != QX_CLI_HTTP_PART_HEAD;
}

int32_t qx_cli_http_format_request(const qx_cli_http_request* request,
                                   char* out, size_t capacity) {
  bool has_token = request->token_or_empty[0] != '\0';
  int written =
    snprintf(out, capacity,
             "%s %s HTTP/1.1\r\nHost: %s\r\n%s%s%sContent-Length: %zu\r\n\r\n",
             request->method, request->path, request->authority,
             has_token ? "X-Scanner-Token: " : "", request->token_or_empty,
             has_token ? "\r\n" : "", request->body_length);
  if(written < 0 || (size_t)written >= capacity) return -1;
  size_t length = (size_t)written;
  if(request->body_length > 0) {
    if(length + request->body_length >= capacity) return -1;
    memcpy(out + length, request->body_or_null, request->body_length);
    length += request->body_length;
  }
  if(length > INT32_MAX) return -1;
  return (int32_t)length;
}
