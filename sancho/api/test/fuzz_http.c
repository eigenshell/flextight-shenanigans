/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fuzz_require.h"
#include "sc_http.h"

#define QUERY_VALUE_SMALL_ENOUGH_TO_TRUNCATE 8
#define QUERY_VALUE_LARGE 256
#define ASCII_DELETE 0x7F

static void require_in_head_and_ended_or_absent_empty(
  const sc_http_parser* parser, const char* text) {
  fuzz_require(text != NULL, "a request's text is never NULL");
  const char* head_end = parser->head + SC_HTTP_HEAD_MAX;
  bool is_in_head = text >= parser->head && text < head_end;
  if(is_in_head == false) {
    fuzz_require(text[0] == 0, "text outside the head is the absent \"\"");
    return;
  }
  fuzz_require(is_text_ended_within(text, (size_t)(head_end - text)),
               "a request's text ends inside the parser's head");
}

static void read_query_both_sizes(const char* raw_query, const char* key) {
  char small[QUERY_VALUE_SMALL_ENOUGH_TO_TRUNCATE];
  char large[QUERY_VALUE_LARGE];
  memset(small, 0, sizeof small);
  memset(large, 0, sizeof large);
  sc_http_param(raw_query, key, small, sizeof small);
  sc_http_param(raw_query, key, large, sizeof large);
  fuzz_require(is_text_ended_within(small, sizeof small),
               "a query value ends inside a small buffer");
  fuzz_require(is_text_ended_within(large, sizeof large),
               "a query value ends inside a large buffer");
}

static bool has_a_control_byte_or_space(const char* text) {
  for(const char* at = text; *at != 0; at++) {
    if((uint8_t)*at <= ' ' || (uint8_t)*at == ASCII_DELETE) return true;
  }
  return false;
}

static void check_request(const sc_http_parser* parser,
                          const sc_http_request* request) {
  fuzz_require(request->method != NULL && request->raw_target != NULL,
               "a parsed head has a method and a target");
  require_in_head_and_ended_or_absent_empty(parser, request->method);
  require_in_head_and_ended_or_absent_empty(parser, request->raw_target);
  fuzz_require(has_a_control_byte_or_space(request->raw_target) == false,
               "a target holds no space or control byte");
  require_in_head_and_ended_or_absent_empty(parser, request->raw_query);
  require_in_head_and_ended_or_absent_empty(parser, request->host);
  require_in_head_and_ended_or_absent_empty(parser, request->last_event_id);
  require_in_head_and_ended_or_absent_empty(parser, request->if_none_match);
  require_in_head_and_ended_or_absent_empty(parser, request->websocket_key);
  fuzz_require(
    is_text_ended_within(request->decoded_path, sizeof request->decoded_path),
    "the decoded path ends inside its buffer");
  fuzz_require(is_text_ended_within(request->token, sizeof request->token),
               "the token ends inside its buffer");
  read_query_both_sizes(request->raw_query, "token");
  read_query_both_sizes(request->raw_query, "from");
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size == 0) return 0;
  size_t chunk_bytes = data[0] > 0 ? data[0] : size;
  const char* bytes = (const char*)data + 1;
  size_t length = size - 1;
  sc_http_parser parser;
  sc_http_reset(&parser);
  size_t at = 0;
  while(at < length) {
    size_t piece = length - at < chunk_bytes ? length - at : chunk_bytes;
    sc_http_request request;
    memset(&request, 0, sizeof request);
    size_t used = 0;
    sc_http_feed_result result =
      sc_http_feed(&parser, bytes + at, piece, &used, &request);
    fuzz_require(used <= piece, "feed uses no more than it was given");
    fuzz_require(parser.length <= SC_HTTP_HEAD_MAX,
                 "the head never outgrows its buffer");
    switch(result) {
      case SC_HTTP_HEAD:
        fuzz_require(used > 0, "a finished head used at least one byte");
        check_request(&parser, &request);
        sc_http_reset(&parser);
        at += used;
        break;
      case SC_HTTP_MORE:
        fuzz_require(used == piece, "asking for more used everything given");
        at += used;
        break;
      case SC_HTTP_BAD:
      case SC_HTTP_TOO_LARGE:
      case SC_HTTP_CHUNKED_BODY:
        return 0;
    }
  }
  return 0;
}
