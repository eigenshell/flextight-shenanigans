/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_http.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define METHOD_MAX 8
#define WEBSOCKET_KEY_MAX 32
#define ASCII_DELETE 0x7F
static const char HEADERS_END[] = "\r\n\r\n";
static const char NONE[] = "";

void sc_http_reset(sc_http_parser* parser) { parser->length = 0; }

static char lower(char c) {
  return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool is_blank(char c) { return c == ' ' || c == '\t'; }

static int hex_value(char c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static int percent_decode(const char* text, size_t n, bool is_form, char* out,
                          size_t capacity) {
  size_t length = 0;
  for(size_t at = 0; at < n; at++) {
    int c = (unsigned char)text[at];
    if(c == '%') {
      if(at + 2 >= n) return -1;
      int high = hex_value(text[at + 1]);
      int low = hex_value(text[at + 2]);
      if(high < 0 || low < 0) return -1;
      c = high * 16 + low;
      at += 2;
    } else if(c == '+' && is_form) {
      c = ' ';
    }
    if(c == 0 || length + 1 >= capacity) return -1;
    out[length++] = (char)c;
  }
  out[length] = 0;
  return 0;
}

int sc_http_param(const char* query, const char* key, char* value_out,
                  size_t value_capacity) {
  size_t key_length = strlen(key);
  const char* at = query;
  while(at != NULL && *at != 0) {
    const char* amp = strchr(at, '&');
    const char* end = amp != NULL ? amp : at + strlen(at);
    if((size_t)(end - at) > key_length &&
       strncmp(at, key, key_length) == 0 &&
       at[key_length] == '=') {
      const char* value = at + key_length + 1;
      return percent_decode(value, (size_t)(end - value), true, value_out,
                            value_capacity);
    }
    at = amp != NULL ? amp + 1 : NULL;
  }
  return -1;
}

static bool has_list_item_ignoring_case(const char* list, const char* name) {
  size_t length = strlen(name);
  const char* at = list;
  while(*at != 0) {
    while(is_blank(*at) || *at == ',') at++;
    size_t i = 0;
    while(i < length && at[i] != 0 && lower(at[i]) == lower(name[i])) i++;
    char after = at[i];
    if(i == length && (after == 0 || after == ',' || is_blank(after))) {
      return true;
    }
    while(*at != 0 && *at != ',') at++;
  }
  return false;
}

static bool is_header(const char* line, const char* name) {
  size_t i = 0;
  while(name[i] != 0 && lower(line[i]) == lower(name[i])) i++;
  return name[i] == 0 && line[i] == ':';
}

typedef struct headers {
  const char* host;
  const char* content_length;
  const char* last_event_id;
  const char* if_none_match;
  const char* token;
  const char* upgrade;
  const char* connection;
  const char* websocket_version;
  const char* websocket_key;
  const char* transfer_encoding;
} headers;

static void take_first_header_value(const char** slot, char* line,
                                    size_t name_length) {
  if(*slot != NONE) return;
  char* value = line + name_length + 1;
  while(is_blank(*value)) value++;
  char* end = value + strlen(value);
  while(end > value && is_blank(end[-1])) *--end = 0;
  *slot = value;
}

#define HEADER_NAME_MAX 24

static void read_header(headers* h, char* line) {
  static const struct {
    char name[HEADER_NAME_MAX];
    size_t offset;
  } WANTED[] = {
    {"Host", offsetof(headers, host)},
    {"Content-Length", offsetof(headers, content_length)},
    {"Last-Event-ID", offsetof(headers, last_event_id)},
    {"If-None-Match", offsetof(headers, if_none_match)},
    {"X-Scanner-Token", offsetof(headers, token)},
    {"Upgrade", offsetof(headers, upgrade)},
    {"Connection", offsetof(headers, connection)},
    {"Sec-WebSocket-Version", offsetof(headers, websocket_version)},
    {"Sec-WebSocket-Key", offsetof(headers, websocket_key)},
    {"Transfer-Encoding", offsetof(headers, transfer_encoding)},
  };
  for(size_t i = 0; i < sizeof WANTED / sizeof WANTED[0]; i++) {
    if(is_header(line, WANTED[i].name)) {
      take_first_header_value((const char**)((char*)h + WANTED[i].offset), line,
                              strlen(WANTED[i].name));
      return;
    }
  }
}

static bool read_content_length(const char* text, uint32_t* length) {
  uint64_t value = 0;
  if(*text == 0) return false;
  for(const char* at = text; *at != 0; at++) {
    if(*at < '0' || *at > '9') return false;
    value = value * 10 + (uint64_t)(*at - '0');
    if(value > SC_HTTP_LENGTH_MAX) return false;
  }
  *length = (uint32_t)value;
  return true;
}

static bool has_a_control_byte(const char* line, size_t length) {
  for(size_t at = 0; at < length; at++) {
    uint8_t byte = (uint8_t)line[at];
    if((byte < ' ' && byte != '\t') || byte == ASCII_DELETE) return true;
  }
  return false;
}

static sc_http_feed_result parse_whole_head(char* head, size_t length,
                                            sc_http_request* request) {
  headers h = {NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE};
  char* request_line = NULL;
  char* line = head;
  for(size_t at = 0; at + 1 < length; at++) {
    if(head[at] != '\r' || head[at + 1] != '\n') continue;
    if(has_a_control_byte(line, (size_t)(head + at - line))) {
      return SC_HTTP_BAD;
    }
    head[at] = 0;
    head[at + 1] = 0;
    if(head + at > line) {
      if(request_line == NULL) {
        request_line = line;
      } else {
        read_header(&h, line);
      }
    }
    line = head + at + 2;
    at++;
  }
  if(request_line == NULL) return SC_HTTP_BAD;
  char* method = request_line;
  char* target = strchr(method, ' ');
  if(target == NULL || target == method) return SC_HTTP_BAD;
  *target++ = 0;
  char* version = strchr(target, ' ');
  if(version != NULL) *version++ = 0;
  if(strlen(method) >= METHOD_MAX || *target == 0) return SC_HTTP_BAD;
  if(strchr(target, '\t') != NULL) return SC_HTTP_BAD;
  if(h.transfer_encoding != NONE) return SC_HTTP_CHUNKED_BODY;

  memset(request, 0, sizeof *request);
  request->method = method;
  request->raw_target = target;
  char* question = strchr(target, '?');
  request->raw_query = question != NULL ? question + 1 : NONE;
  size_t path_length =
    question != NULL ? (size_t)(question - target) : strlen(target);
  if(percent_decode(target, path_length, false, request->decoded_path,
                    sizeof request->decoded_path)) {
    return SC_HTTP_BAD;
  }
  request->host = h.host;
  request->last_event_id = h.last_event_id;
  request->if_none_match = h.if_none_match;
  if(h.content_length != NONE &&
     !read_content_length(h.content_length, &request->content_length)) {
    return SC_HTTP_BAD;
  }
  if(h.token != NONE) {
    snprintf(request->token, sizeof request->token, "%s", h.token);
  } else if(sc_http_param(request->raw_query, "token", request->token,
                          sizeof request->token) != 0) {
    request->token[0] = 0;
  }
  request->websocket_key =
    strlen(h.websocket_key) < WEBSOCKET_KEY_MAX ? h.websocket_key : NONE;
  request->is_websocket =
    has_list_item_ignoring_case(h.upgrade, "websocket") &&
    has_list_item_ignoring_case(h.connection, "upgrade") &&
    strcmp(h.websocket_version, "13") == 0 &&
    request->websocket_key[0] != 0;
  request->is_keep_alive = version != NULL &&
                           strcmp(version, "HTTP/1.1") == 0 &&
                           !has_list_item_ignoring_case(h.connection, "close");
  return SC_HTTP_HEAD;
}

sc_http_feed_result sc_http_feed(sc_http_parser* parser, const char* bytes,
                                 size_t n, size_t* used,
                                 sc_http_request* request) {
  size_t before = parser->length;
  size_t room = SC_HTTP_HEAD_MAX - before;
  size_t copied = n < room ? n : room;
  memcpy(parser->head + before, bytes, copied);
  parser->length += copied;
  size_t from = before > 3 ? before - 3 : 0;
  for(size_t at = from; at + 4 <= parser->length; at++) {
    if(memcmp(parser->head + at, HEADERS_END, 4) != 0) continue;
    parser->length = at + 4;
    *used = parser->length - before;
    return parse_whole_head(parser->head, parser->length, request);
  }
  *used = copied;
  return copied < n || parser->length == SC_HTTP_HEAD_MAX ? SC_HTTP_TOO_LARGE
                                                          : SC_HTTP_MORE;
}

sc_http_refusal sc_http_refusal_of(sc_http_feed_result refused) {
  sc_http_refusal refusal = {400, SC_HTTP_BAD_REQUEST_MESSAGE};
  switch(refused) {
    case SC_HTTP_TOO_LARGE:
      refusal.code = 431;
      break;
    case SC_HTTP_CHUNKED_BODY:
      refusal.message = SC_HTTP_CHUNKED_BODY_MESSAGE;
      break;
    case SC_HTTP_MORE:
    case SC_HTTP_HEAD:
    case SC_HTTP_BAD:
      break;
  }
  return refusal;
}

const char* sc_http_reason(int code) {
  switch(code) {
    case 101:
      return "Switching Protocols";
    case 200:
      return "OK";
    case 202:
      return "Accepted";
    case 301:
      return "Moved Permanently";
    case 302:
      return "Found";
    case 304:
      return "Not Modified";
    case 400:
      return "Bad Request";
    case 401:
      return "Unauthorized";
    case 403:
      return "Forbidden";
    case 404:
      return "Not Found";
    case 405:
      return "Method Not Allowed";
    case 409:
      return "Conflict";
    case 413:
      return "Payload Too Large";
    case 422:
      return "Unprocessable Entity";
    case 431:
      return "Request Header Fields Too Large";
    case 500:
      return "Internal Server Error";
    case 502:
      return "Bad Gateway";
    case 503:
      return "Service Unavailable";
    case 507:
      return "Insufficient Storage";
    default:
      return "Error";
  }
}

static bool add(char* out, size_t capacity, size_t* length, const char* name,
                const char* value) {
  if(value == NULL) return true;
  int written =
    snprintf(out + *length, capacity - *length, "%s: %s\r\n", name, value);
  if(written < 0 || (size_t)written >= capacity - *length) return false;
  *length += (size_t)written;
  return true;
}

int32_t sc_http_format_head(const sc_http_head* head, char* out,
                            size_t capacity) {
  char number[24];
  size_t length = 0;
  if(capacity == 0) return -1;
  int written = snprintf(out, capacity, "HTTP/1.1 %d %s\r\n", head->code,
                         sc_http_reason(head->code));
  if(written < 0 || (size_t)written >= capacity) return -1;
  length = (size_t)written;
  snprintf(number, sizeof number, "%llu", (unsigned long long)head->length);
  bool is_whole =
    add(out, capacity, &length, "Content-Type", head->type) &&
    add(out, capacity, &length, "Content-Length",
        head->length == SC_HTTP_NO_LENGTH ? NULL : number) &&
    add(out, capacity, &length, "Cache-Control", head->cache) &&
    add(out, capacity, &length, "ETag", head->etag) &&
    add(out, capacity, &length, "Location", head->location) &&
    add(out, capacity, &length, "Content-Encoding", head->encoding) &&
    add(out, capacity, &length, "Transfer-Encoding",
        head->is_chunked ? "chunked" : NULL) &&
    add(out, capacity, &length, "Connection",
        head->is_keep_alive ? "keep-alive" : "close");
  if(!is_whole || length + 3 > capacity || length + 2 > INT32_MAX) {
    out[0] = 0;
    return -1;
  }
  memcpy(out + length, "\r\n", 3);
  return (int32_t)(length + 2);
}
