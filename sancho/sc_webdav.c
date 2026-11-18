/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The WebDAV upload stream (sc_webdav.h): the url parse, Basic auth,
 * the HTTP/1.1 response reader, and on them the upload (segments,
 * retries, resume, the give-up) and the probe. */
#include "sc_webdav.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* the response head at its longest */
#define HEAD_MAX 2048
/* a chunk-size or trailer line kept (the rest is skipped) */
#define LINE_MAX 128
/* a receive's wait when the config gives none */
#define IO_TIMEOUT_MS 10000
/* a chunk at its largest (1 TiB): more is a bad size line */
#define CHUNK_MAX ((uint64_t)1 << 40)
/* the DELETE of a partial file: one try, this long */
#define CANCEL_TIMEOUT_MS 5000
/* after a send failed: how long an answer sent before the body was read
 * (a 401, a 507) is waited for */
#define EARLY_ANSWER_MS 2000
/* the probe's file, below the target's url */
#define PROBE_PATH ".sancho-probe"

static const char URL_REASON[] =
  "url: http(s)://host[:port]/path, printable, no spaces";

static bool is_host_char(char c) {
  return (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') ||
         c == '.' ||
         c == '-';
}

/* text's scheme, host and port into url (its base left alone); *rest:
 * past them, at the path ("" or '/'). 0, or -1 with reason. */
static int32_t parse_origin(const char* text, sc_url* url, const char** rest,
                            char reason[SC_REASON_MAX]) {
  const char* at = text;
  if(strncmp(at, "https://", 8) == 0) {
    url->is_tls = true;
    url->port = 443;
    at += 8;
  } else if(strncmp(at, "http://", 7) == 0) {
    url->port = 80;
    at += 7;
  } else {
    snprintf(reason, SC_REASON_MAX, "%s", URL_REASON);
    return -1;
  }
  size_t host = 0;
  while(at[host] != 0 && at[host] != '/' && at[host] != ':') host++;
  if(host == 0 || host >= sizeof url->host) {
    snprintf(reason, SC_REASON_MAX, "url: no host");
    return -1;
  }
  for(size_t i = 0; i < host; i++) {
    if(is_host_char(at[i]) == false) {
      snprintf(reason, SC_REASON_MAX, "url: a bad host character");
      return -1;
    }
  }
  memcpy(url->host, at, host);
  at += host;
  if(*at == ':') {
    uint32_t port = 0;
    at++;
    while(*at >= '0' && *at <= '9' && port <= 65535) {
      port = port * 10 + (uint32_t)(*at++ - '0');
    }
    if(port == 0 || port > 65535 || (*at != 0 && *at != '/')) {
      snprintf(reason, SC_REASON_MAX, "url: a bad port");
      return -1;
    }
    url->port = (uint16_t)port;
  }
  *rest = at;
  return 0;
}

int32_t sc_parse_url(const char* text, sc_url* url,
                     char reason[SC_REASON_MAX]) {
  memset(url, 0, sizeof *url);
  const char* at;
  if(parse_origin(text, url, &at, reason) != 0) return -1;
  size_t length = strlen(at);
  if(length >= sizeof url->base) {
    snprintf(reason, SC_REASON_MAX, "url: too long");
    return -1;
  }
  for(size_t i = 0; i < length; i++) {
    if(at[i] <= ' ' || at[i] > '~') {
      snprintf(reason, SC_REASON_MAX, "%s", URL_REASON);
      return -1;
    }
  }
  memcpy(url->base, at, length);
  while(length > 0 && url->base[length - 1] == '/') url->base[--length] = 0;
  return 0;
}

/* n bytes of plain as base64 into out from at (NUL-ended, cut at
 * capacity, which must be at least at + 1) */
static void base64(const char* plain, size_t n, char* out, size_t capacity,
                   size_t at) {
  static const char ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for(size_t i = 0; i < n && at + 4 < capacity; i += 3) {
    uint32_t v = (uint32_t)(uint8_t)plain[i] << 16;
    if(i + 1 < n) v |= (uint32_t)(uint8_t)plain[i + 1] << 8;
    if(i + 2 < n) v |= (uint8_t)plain[i + 2];
    out[at++] = ALPHABET[(v >> 18) & 63];
    out[at++] = ALPHABET[(v >> 12) & 63];
    out[at++] = i + 1 < n ? ALPHABET[(v >> 6) & 63] : '=';
    out[at++] = i + 2 < n ? ALPHABET[v & 63] : '=';
  }
  out[at < capacity ? at : capacity - 1] = 0;
}

void sc_basic_authorization(const char* user, const char* password, char* out,
                            size_t capacity) {
  char plain[SC_TARGET_USER_MAX + SC_TARGET_PASSWORD_MAX + 2];
  int written = snprintf(plain, sizeof plain, "%s:%s", user, password);
  size_t n = written < 0 ? 0 : (size_t)written;
  if(n >= sizeof plain) n = sizeof plain - 1;
  if(capacity == 0) return;
  size_t at = (size_t)snprintf(out, capacity, "Basic ");
  base64(plain, n, out, capacity, at < capacity ? at : capacity - 1);
  /* the password does not stay on the stack */
  volatile char* wipe = plain;
  for(size_t i = 0; i < sizeof plain; i++) wipe[i] = 0;
}

/* the response's bytes as they come: a small buffer over net->receive */
typedef struct reader {
  const sc_net_ops* net;
  uint32_t timeout_ms;
  uint8_t bytes[512];
  size_t length, at;
  bool is_closed;
  /* the body kept (NULL: drained) */
  char* body;
  size_t capacity, kept;
  /* not NULL: the body compared with source's bytes instead (same_bytes):
   * the first skip bytes passed over, then wanted bytes; a 200 skips
   * from (the whole file), a 206 nothing (the range asked for) */
  sc_upload_source* source;
  void* context;
  uint64_t from, skip, wanted, seen;
  bool is_same;
  uint8_t want[64];
} reader;

/* the next byte, receiving at most want bytes when the buffer is empty
 * (a body never reads past its end); -1 at the close, -2 on an error or
 * a timeout */
static int32_t next_byte(reader* k, uint64_t want) {
  if(k->at == k->length) {
    if(k->is_closed) return -1;
    size_t ask = want < sizeof k->bytes ? (size_t)want : sizeof k->bytes;
    if(ask == 0) ask = 1;
    int32_t n = k->net->receive(k->net->context, k->bytes, ask, k->timeout_ms);
    if(n < 0) return -2;
    if(n == 0) {
      k->is_closed = true;
      return -1;
    }
    k->length = (size_t)n;
    k->at = 0;
  }
  return k->bytes[k->at++];
}

/* one body byte against source's: is_same false at the first other
 * one or past wanted */
static void compare(reader* k, int32_t byte) {
  uint64_t i = k->seen++;
  if(i < k->skip) return;
  i -= k->skip;
  if(i >= k->wanted) {
    k->is_same = false;
    return;
  }
  size_t slot = (size_t)(i % sizeof k->want);
  if(slot == 0) {
    uint64_t left = k->wanted - i;
    size_t n = left < sizeof k->want ? (size_t)left : sizeof k->want;
    k->source(k->context, i, k->want, n);
  }
  if(k->want[slot] != (uint8_t)byte) k->is_same = false;
}

static void keep(reader* k, int32_t byte) {
  if(k->source != NULL) {
    compare(k, byte);
    return;
  }
  if(k->body != NULL && k->kept + 1 < k->capacity) {
    k->body[k->kept++] = (char)byte;
  }
}

/* length body bytes, kept; 0, or -1 when cut short */
static int32_t read_body(reader* k, uint64_t length) {
  for(uint64_t i = 0; i < length; i++) {
    int32_t byte = next_byte(k, length - i);
    if(byte < 0) return -1;
    keep(k, byte);
  }
  return 0;
}

/* one line up to '\n', its first LINE_MAX - 1 bytes kept without the
 * CRLF; 0, or -1 when cut short */
static int32_t read_line(reader* k, char line[LINE_MAX]) {
  size_t n = 0;
  for(;;) {
    int32_t byte = next_byte(k, 1);
    if(byte < 0) return -1;
    if(byte == '\n') break;
    if(n + 1 < LINE_MAX) line[n++] = (char)byte;
  }
  if(n > 0 && line[n - 1] == '\r') n--;
  line[n] = 0;
  return 0;
}

static int32_t hex_digit(char c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/* a chunked body to its 0 chunk and the trailer's empty line */
static int32_t read_chunked(reader* k) {
  char line[LINE_MAX];
  for(;;) {
    if(read_line(k, line) != 0 || hex_digit(line[0]) < 0) return -1;
    uint64_t size = 0;
    for(const char* c = line; hex_digit(*c) >= 0; c++) {
      size = size * 16 + (uint64_t)hex_digit(*c);
      if(size > CHUNK_MAX) return -1;
    }
    if(size == 0) break;
    if(read_body(k, size) != 0) return -1;
    if(read_line(k, line) != 0 || line[0] != 0) return -1;
  }
  do {
    if(read_line(k, line) != 0) return -1;
  } while(line[0] != 0);
  return 0;
}

static char lower(char c) {
  return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* is line "<name>:" (any case); value: past the colon and spaces */
static bool is_header(const char* line, const char* name, const char** value) {
  size_t i = 0;
  for(; name[i] != 0; i++) {
    if(lower(line[i]) != name[i]) return false;
  }
  if(line[i] != ':') return false;
  for(i++; line[i] == ' ' || line[i] == '\t'; i++) continue;
  *value = line + i;
  return true;
}

/* does text hold word (lower case), in any case */
static bool has_word(const char* text, const char* word) {
  size_t length = strlen(word);
  for(; *text != 0; text++) {
    size_t i = 0;
    while(i < length && lower(text[i]) == word[i]) i++;
    if(i == length) return true;
  }
  return false;
}

/* a header's decimal value (the whole number), -1 when it is none */
static int64_t header_number(const char* value) {
  if(*value < '0' || *value > '9') return -1;
  int64_t n = 0;
  for(; *value >= '0' && *value <= '9'; value++) {
    n = n * 10 + (*value - '0');
    if(n > (int64_t)CHUNK_MAX) return -1;
  }
  return n;
}

/* does the comma list hold token exactly (any case, spaces around) */
static bool has_token(const char* list, const char* token) {
  size_t length = strlen(token);
  const char* at = list;
  while(*at != 0) {
    while(*at == ' ' || *at == ',') at++;
    size_t i = 0;
    while(i < length && lower(at[i]) == token[i]) i++;
    const char* end = at + i;
    while(*end == ' ') end++;
    if(i == length && (*end == ',' || *end == 0)) return true;
    while(*at != 0 && *at != ',') at++;
  }
  return false;
}

/* The head's lines into response; location (not NULL): the Location
 * header's value, "" when none or longer than capacity - 1. 0, or -1
 * when it is not HTTP/1.x. */
static int32_t parse_head(char* head, sc_http_response* response,
                          char* location, size_t capacity) {
  memset(response, 0, sizeof *response);
  response->content_length = -1;
  response->upload_offset = -1;
  response->upload_length = -1;
  if(location != NULL) location[0] = 0;
  bool is_status = strncmp(head, "HTTP/1.", 7) == 0 &&
                   head[7] >= '0' &&
                   head[7] <= '9' &&
                   head[8] == ' ';
  for(int i = 9; is_status && i < 12; i++) {
    is_status = head[i] >= '0' && head[i] <= '9';
  }
  if(is_status == false || (head[12] != ' ' && head[12] != '\r')) return -1;
  response->status =
    (head[9] - '0') * 100 + (head[10] - '0') * 10 + (head[11] - '0');
  response->is_close = head[7] == '0';
  char* line = strstr(head, "\r\n") + 2;
  while(*line != '\r' && *line != 0) {
    char* end = strstr(line, "\r\n");
    *end = 0;
    const char* value;
    if(is_header(line, "content-length", &value)) {
      if(*value < '0' || *value > '9') return -1;
      int64_t length = 0;
      for(; *value >= '0' && *value <= '9'; value++) {
        length = length * 10 + (*value - '0');
        if(length > (int64_t)CHUNK_MAX) return -1;
      }
      response->content_length = length;
    } else if(is_header(line, "transfer-encoding", &value)) {
      response->is_chunked = has_word(value, "chunked");
    } else if(is_header(line, "connection", &value)) {
      response->is_close = has_word(value, "close");
    } else if(is_header(line, "upload-offset", &value)) {
      response->upload_offset = header_number(value);
    } else if(is_header(line, "upload-length", &value)) {
      response->upload_length = header_number(value);
    } else if(is_header(line, "tus-resumable", &value)) {
      response->is_tus = true;
    } else if(is_header(line, "tus-extension", &value)) {
      response->has_creation = has_token(value, "creation");
    } else if(location != NULL && is_header(line, "location", &value)) {
      size_t length = strlen(value);
      if(length < capacity) memcpy(location, value, length + 1);
    }
    line = end + 2;
  }
  return 0;
}

/* one head, to its empty line, into head (NUL-ended); 0, or -1 */
static int32_t read_head(reader* k, char head[HEAD_MAX]) {
  size_t n = 0;
  for(;;) {
    int32_t byte = next_byte(k, HEAD_MAX);
    if(byte < 0 || n + 1 >= HEAD_MAX) return -1;
    head[n++] = (char)byte;
    head[n] = 0;
    if(n >= 4 && strcmp(head + n - 4, "\r\n\r\n") == 0) return 0;
  }
}

/* sc_http_read_response through k (its body or source set, the rest
 * zero) */
static int32_t read_into(sc_upload* upload, bool is_head,
                         sc_http_response* response, reader* k) {
  char head[HEAD_MAX];
  k->net = upload->config.net;
  k->timeout_ms = upload->config.io_timeout_ms != 0
                    ? upload->config.io_timeout_ms
                    : IO_TIMEOUT_MS;
  if(k->body != NULL && k->capacity > 0) k->body[0] = 0;
  /* 1xx (100 Continue) comes before the answer itself */
  do {
    char* location = upload->is_creating ? upload->location : NULL;
    if(read_head(k, head) != 0 ||
       parse_head(head, response, location, sizeof upload->location) != 0) {
      return -1;
    }
  } while(response->status >= 100 && response->status < 200);
  if(k->source != NULL && response->status != 206) k->skip = k->from;
  bool has_body =
    is_head == false && response->status != 204 && response->status != 304;
  int32_t rc = 0;
  if(has_body && response->is_chunked) {
    rc = read_chunked(k);
  } else if(has_body && response->content_length >= 0) {
    rc = read_body(k, (uint64_t)response->content_length);
  } else if(has_body) {
    /* to the close */
    response->is_close = true;
    int32_t byte;
    while((byte = next_byte(k, sizeof k->bytes)) >= 0) keep(k, byte);
    rc = byte == -1 ? 0 : -1;
  }
  if(k->body != NULL && k->capacity > 0) k->body[k->kept] = 0;
  return rc;
}

int32_t sc_http_read_response(sc_upload* upload, bool is_head,
                              sc_http_response* response, char* body,
                              size_t capacity) {
  reader k;
  memset(&k, 0, sizeof k);
  k.body = body;
  k.capacity = capacity;
  return read_into(upload, is_head, response, &k);
}

static uint32_t io_timeout(const sc_upload* u) {
  return u->config.io_timeout_ms != 0 ? u->config.io_timeout_ms : IO_TIMEOUT_MS;
}

static bool is_2xx(int32_t status) { return status >= 200 && status < 300; }

static bool is_aborted(const sc_upload* u) {
  return u->config.abort != NULL && *u->config.abort != 0;
}

/* the connection closed (an open request with it) */
static void disconnect(sc_upload* u) {
  if(u->is_connected) u->config.net->close(u->config.net->context);
  u->is_connected = false;
  u->is_request_open = false;
}

/* reason for a status: 401 unauthorized, 403 forbidden, 507 insufficient
 * storage; true for those three */
static bool is_fatal(int32_t status, char reason[SC_REASON_MAX]) {
  switch(status) {
    case 401:
      snprintf(reason, SC_REASON_MAX, "target: 401 unauthorized");
      return true;
    case 403:
      snprintf(reason, SC_REASON_MAX, "target: 403 forbidden");
      return true;
    case 507:
      snprintf(reason, SC_REASON_MAX, "target: 507 insufficient storage");
      return true;
    default:
      return false;
  }
}

/* a refused request: FATAL for the three of is_fatal, else FAILED
 * "target: <status> on <what>" */
static sc_upload_result judge(int32_t status, const char* what,
                              char reason[SC_REASON_MAX]) {
  if(is_fatal(status, reason)) return SC_UPLOAD_FATAL;
  snprintf(reason, SC_REASON_MAX, "target: %d on %s", (int)status, what);
  return SC_UPLOAD_FAILED;
}

/* connected (again) when not; 0, -1 (a retry may mend it) or -2 (a
 * refusal for good: TLS, the LAN rule), with reason */
static int32_t ensure_connected(sc_upload* u, char reason[SC_REASON_MAX]) {
  if(u->is_connected) return 0;
  const sc_net_ops* net = u->config.net;
  char why[SC_REASON_MAX] = "";
  /* plain http only to a LAN address */
  int32_t rc =
    net->connect(net->context, u->url.host, u->url.port, u->url.is_tls,
                 u->url.is_tls == false, io_timeout(u), why);
  if(rc != 0) {
    snprintf(reason, SC_REASON_MAX, "target: %.200s", why);
    return rc == -2 ? -2 : -1;
  }
  u->is_connected = true;
  return 0;
}

/* the request heads and the Basic auth do not stay in memory */
static void wipe_credentials(sc_upload* u) {
  volatile uint8_t* buffer = u->buffer;
  for(size_t i = 0; i < sizeof u->buffer; i++) buffer[i] = 0;
  volatile char* authorization = u->authorization;
  for(size_t i = 0; i < sizeof u->authorization; i++) authorization[i] = 0;
}

/* text[*at..] gets the formatted line; false once it does not fit */
static bool append(char* text, size_t capacity, size_t* at, const char* format,
                   ...) {
  va_list args;
  va_start(args, format);
  int n = vsnprintf(text + *at, capacity - *at, format, args);
  va_end(args);
  if(n < 0 || (size_t)n >= capacity - *at) return false;
  *at += (size_t)n;
  return true;
}

/* one request's head: method, the full path (the url's base, '/',
 * path; a path starting with '/' as it is: a TUS upload URL's), the
 * headers; Content-Range when range_start >= 0 (a GET: Range, the
 * bytes asked for); is_new: If-None-Match: * (the server refuses with
 * 412 rather than overwrite); extra (NULL: none): more header lines,
 * each CRLF-ended. 0, or -1 */
static int32_t send_head(sc_upload* u, const char* method, const char* path,
                         uint64_t length, int64_t range_start,
                         uint64_t range_end, bool is_new, const char* extra) {
  char* text = (char*)u->buffer;
  size_t capacity = sizeof u->buffer, at = 0;
  bool is_default_port = u->url.port == (u->url.is_tls ? 443 : 80);
  bool is_absolute = path[0] == '/';
  bool fits = append(text, capacity, &at, "%s %s%s%s HTTP/1.1\r\nHost: %s",
                     method, is_absolute ? "" : u->url.base,
                     is_absolute ? "" : "/", path, u->url.host);
  if(fits && is_default_port == false) {
    fits = append(text, capacity, &at, ":%u", (unsigned)u->url.port);
  }
  fits = fits && append(text, capacity, &at, "\r\n");
  if(fits && u->authorization[0] != 0) {
    fits =
      append(text, capacity, &at, "Authorization: %s\r\n", u->authorization);
  }
  fits = fits &&
         append(text, capacity, &at, "Content-Length: %" PRIu64 "\r\n", length);
  if(fits && is_new) fits = append(text, capacity, &at, "If-None-Match: *\r\n");
  if(fits && extra != NULL) fits = append(text, capacity, &at, "%s", extra);
  bool is_get = strcmp(method, "GET") == 0;
  if(fits && range_start >= 0 && is_get) {
    fits = append(text, capacity, &at, "Range: bytes=%" PRId64 "-%" PRIu64
                  "\r\n", range_start, range_end);
  } else if(fits && range_start >= 0) {
    fits = append(text, capacity, &at,
                  "Content-Range: bytes %" PRId64 "-%" PRIu64 "/*\r\n",
                  range_start, range_end);
  }
  fits = fits && append(text, capacity, &at, "\r\n");
  if(fits == false) return -1;
  const sc_net_ops* net = u->config.net;
  return net->send(net->context, u->buffer, at, io_timeout(u)) == 0 ? 0 : -1;
}

/* the segment's bytes through the buffer from source; *sent: how many
 * went before an error. 0, or -1 */
static int32_t send_body(sc_upload* u, uint64_t length,
                         sc_upload_source* source, void* context,
                         uint64_t* sent) {
  const sc_net_ops* net = u->config.net;
  *sent = 0;
  while(*sent < length) {
    uint64_t left = length - *sent;
    size_t n = left < sizeof u->buffer ? (size_t)left : sizeof u->buffer;
    source(context, *sent, u->buffer, n);
    if(net->send(net->context, u->buffer, n, io_timeout(u)) != 0) return -1;
    *sent += n;
  }
  return 0;
}

/* After a send failed: the server may have answered before it read
 * the body (a 401, a 507) and closed. 0 with that answer when one came
 * within EARLY_ANSWER_MS and is not a 2xx (a cut body is never taken),
 * else -1. */
static int32_t read_early_answer(sc_upload* u, sc_http_response* response) {
  if(u->is_connected == false) return -1;
  uint32_t timeout = u->config.io_timeout_ms;
  u->config.io_timeout_ms = EARLY_ANSWER_MS;
  int32_t rc = sc_http_read_response(u, false, response, NULL, 0);
  u->config.io_timeout_ms = timeout;
  return rc == 0 && is_2xx(response->status) == false ? 0 : -1;
}

/* exchange's request with extra header lines (send_head's) */
static int32_t exchange_with(sc_upload* u, const char* method,
                             const char* path, const char* extra,
                             uint64_t length, sc_upload_source* source,
                             void* context, sc_http_response* response,
                             char reason[SC_REASON_MAX]);

/* one request (its head; length body bytes from source; is_new as
 * send_head's) and its response into *response (body: as
 * sc_http_read_response keeps it). 0; -1 on an I/O error, the
 * connection closed (reason); -2 a connect refused for good (reason) */
static int32_t exchange_full(sc_upload* u, const char* method,
                             const char* path, uint64_t length,
                             int64_t range_start, bool is_new,
                             const char* extra, sc_upload_source* source,
                             void* context, sc_http_response* response,
                             char* body, size_t capacity,
                             char reason[SC_REASON_MAX]) {
  int32_t connected = ensure_connected(u, reason);
  if(connected != 0) return connected;
  uint64_t range_end =
    range_start >= 0 && length > 0 ? (uint64_t)range_start + length - 1 : 0;
  uint64_t sent = 0;
  if(send_head(u, method, path, length, range_start, range_end, is_new,
               extra) != 0 ||
     (length > 0 && send_body(u, length, source, context, &sent) != 0)) {
    bool is_answered = read_early_answer(u, response) == 0;
    disconnect(u);
    if(is_answered) return 0;
    snprintf(reason, SC_REASON_MAX, "target: lost connection on %s", method);
    return -1;
  }
  bool is_head = strcmp(method, "HEAD") == 0;
  if(sc_http_read_response(u, is_head, response, body, capacity) != 0) {
    disconnect(u);
    snprintf(reason, SC_REASON_MAX, "target: no answer to %s", method);
    return -1;
  }
  if(response->is_close) disconnect(u);
  return 0;
}

static int32_t exchange(sc_upload* u, const char* method, const char* path,
                        uint64_t length, int64_t range_start, bool is_new,
                        sc_upload_source* source, void* context,
                        sc_http_response* response, char* body, size_t capacity,
                        char reason[SC_REASON_MAX]) {
  return exchange_full(u, method, path, length, range_start, is_new, NULL,
                       source, context, response, body, capacity, reason);
}

static int32_t exchange_with(sc_upload* u, const char* method,
                             const char* path, const char* extra,
                             uint64_t length, sc_upload_source* source,
                             void* context, sc_http_response* response,
                             char reason[SC_REASON_MAX]) {
  return exchange_full(u, method, path, length, -1, false, extra, source,
                       context, response, NULL, 0, reason);
}

/* Does u->path hold, from byte from on, exactly length bytes equal to
 * the config's landed_source (the lost answer's write)? A GET with
 * Range; a 200 of the whole file is compared past from. 0 with
 * *is_same; -1 or -2 as exchange's. */
static int32_t same_bytes(sc_upload* u, uint64_t from, uint64_t length,
                          bool* is_same, char reason[SC_REASON_MAX]) {
  *is_same = false;
  int32_t connected = ensure_connected(u, reason);
  if(connected != 0) return connected;
  if(send_head(u, "GET", u->path, 0, (int64_t)from, from + length - 1, false,
               NULL) != 0) {
    disconnect(u);
    snprintf(reason, SC_REASON_MAX, "target: lost connection on GET");
    return -1;
  }
  reader k;
  memset(&k, 0, sizeof k);
  k.source = u->config.landed_source;
  k.context = u->config.landed_context;
  k.from = from;
  k.wanted = length;
  k.is_same = true;
  sc_http_response h;
  if(read_into(u, false, &h, &k) != 0) {
    disconnect(u);
    snprintf(reason, SC_REASON_MAX, "target: no answer to GET");
    return -1;
  }
  if(h.is_close) disconnect(u);
  bool is_read = h.status == 200 || h.status == 206;
  *is_same = is_read && k.is_same && k.seen == k.skip + length;
  return 0;
}

/* the backoff wait before try n (0, 1, ...): 1, 2, 4, 8, then 15 s */
static uint32_t backoff_ms(uint32_t n) { return n < 4 ? 1000u << n : 15000; }

/* After a failure a wait may mend: the backoff waited and true; false
 * with reason when the next wait would pass the budget, counted from
 * the first failure since the last success (output spec 6's "gave up
 * after 60 s"), or when an abort came. */
static bool wait_to_retry(sc_upload* u, char reason[SC_REASON_MAX]) {
  const sc_net_ops* net = u->config.net;
  uint32_t now = net->now_ms(net->context);
  if(u->failures == 0) u->failing_since_ms = now;
  uint32_t spent = now - u->failing_since_ms;
  uint32_t wait = backoff_ms(u->failures);
  disconnect(u);
  /* the caller retries; reason stays the failure's */
  if(u->config.give_up_ms == 0) return false;
  if(spent + wait > u->config.give_up_ms) {
    snprintf(reason, SC_REASON_MAX,
             "target: gave up after %u s at %" PRIu64 " B",
             (unsigned)(u->config.give_up_ms / 1000), u->acknowledged);
    return false;
  }
  if(u->config.report != NULL) {
    char line[64];
    snprintf(line, sizeof line, "reconnecting to target (%us)",
             (unsigned)(wait / 1000));
    u->config.report(u->config.report_context, line);
  }
  net->sleep_ms(net->context, wait);
  u->failures++;
  if(is_aborted(u)) {
    snprintf(reason, SC_REASON_MAX, "aborted");
    return false;
  }
  return true;
}

/* A step of the upload's start. */
typedef enum {
  STEP_OK,
  /* a wait may mend it (a lost connection, a 5xx) */
  STEP_RETRY,
  STEP_FAILED,
  STEP_FATAL
} begin_step;

/* exchange's -1 / -2 as a step */
static begin_step lost_step(int32_t rc) {
  return rc == -2 ? STEP_FATAL : STEP_RETRY;
}

/* a refused answer as a step: FATAL for the three of is_fatal, RETRY
 * for a 5xx but 501, else FAILED "target: <status> on <what>" */
static begin_step judge_step(int32_t status, const char* what,
                             char reason[SC_REASON_MAX]) {
  if(is_fatal(status, reason)) return STEP_FATAL;
  snprintf(reason, SC_REASON_MAX, "target: %d on %s", (int)status, what);
  return status >= 500 && status != 501 ? STEP_RETRY : STEP_FAILED;
}

int32_t sc_suffixed_name(const char* path, uint32_t n, char* out,
                         size_t capacity) {
  const char* slash = strrchr(path, '/');
  const char* name = slash != NULL ? slash + 1 : path;
  const char* dot = strrchr(name, '.');
  /* ".hidden" has no extension */
  if(dot == name) dot = NULL;
  size_t stem = dot != NULL ? (size_t)(dot - path) : strlen(path);
  int written = n <= 1 ? snprintf(out, capacity, "%s", path)
                       : snprintf(out, capacity, "%.*s_%u%s", (int)stem, path,
                                  (unsigned)n, dot != NULL ? dot : "");
  return written < 0 || (size_t)written >= capacity ? -1 : 0;
}

/* u->path: u->wanted with u->suffix; 0, or -1 (too long) */
static int32_t name_path(sc_upload* u) {
  return sc_suffixed_name(u->wanted, u->suffix, u->path, sizeof u->path);
}

/* the highest number path may get: 1 for an exact name */
static uint32_t last_suffix(const sc_upload* u) {
  return u->config.is_exact ? 1 : SC_UPLOAD_SUFFIX_MAX;
}

/* HEAD each name from u->suffix on until one is not there (404) */
static begin_step pick_name(sc_upload* u, char reason[SC_REASON_MAX]) {
  for(; u->suffix <= last_suffix(u); u->suffix++) {
    if(name_path(u) != 0) {
      snprintf(reason, SC_REASON_MAX, "target: a bad path");
      return STEP_FAILED;
    }
    sc_http_response h;
    int32_t rc = exchange(u, "HEAD", u->path, 0, -1, false, NULL, NULL, &h,
                          NULL, 0, reason);
    if(rc != 0) return lost_step(rc);
    if(h.status == 404) return STEP_OK;
    if(is_2xx(h.status) == false) return judge_step(h.status, "HEAD", reason);
    /* a retry after a lost answer: the name holding exactly this
     * segment is the lost write's, never a second copy */
    uint64_t length = u->config.landed_length;
    bool is_candidate = u->config.landed_source != NULL &&
                        length > 0 &&
                        h.content_length == (int64_t)length;
    if(is_candidate == false) continue;
    bool is_same = false;
    rc = same_bytes(u, 0, length, &is_same, reason);
    if(rc != 0) return lost_step(rc);
    if(is_same) {
      u->is_landed = true;
      return STEP_OK;
    }
  }
  if(u->config.is_exact) {
    snprintf(reason, SC_REASON_MAX, "target: %.200s exists", u->wanted);
    return STEP_FAILED;
  }
  snprintf(reason, SC_REASON_MAX, "target: %.200s: _2 to _%d taken too",
           u->wanted, SC_UPLOAD_SUFFIX_MAX);
  return STEP_FAILED;
}

/* the free name, MKCOL for each folder of the path; without
 * Content-Range resume the one PUT's head */
static begin_step begin_steps(sc_upload* u, char reason[SC_REASON_MAX]) {
  begin_step picked = pick_name(u, reason);
  if(picked != STEP_OK) return picked;
  sc_resume_dialect resume = u->config.target->resume;
  if(u->is_landed) {
    u->is_single = resume != SC_RESUME_CONTENT_RANGE;
    u->acknowledged = u->config.landed_length;
    u->has_begun = true;
    return STEP_OK;
  }
  for(size_t i = 0; u->path[i] != 0; i++) {
    if(u->path[i] != '/') continue;
    char folder[sizeof u->path];
    memcpy(folder, u->path, i);
    folder[i] = 0;
    sc_http_response h;
    int32_t rc = exchange(u, "MKCOL", folder, 0, -1, false, NULL, NULL, &h,
                          NULL, 0, reason);
    if(rc != 0) return lost_step(rc);
    /* made, already there, or there under a '/' */
    if(h.status == 201 || h.status == 405 || h.status == 301) continue;
    if(is_fatal(h.status, reason)) return STEP_FATAL;
    snprintf(reason, SC_REASON_MAX, "target: MKCOL %.200s: %d", folder,
             (int)h.status);
    return h.status >= 500 && h.status != 501 ? STEP_RETRY : STEP_FAILED;
  }
  u->is_single = resume != SC_RESUME_CONTENT_RANGE;
  if(u->is_single == false) {
    u->has_begun = true;
    return STEP_OK;
  }
  /* the MKCOL's answer may have closed the connection */
  int32_t connected = ensure_connected(u, reason);
  if(connected != 0) return lost_step(connected);
  if(send_head(u, "PUT", u->path, u->total, -1, 0, true, NULL) != 0) {
    disconnect(u);
    snprintf(reason, SC_REASON_MAX, "target: lost connection on PUT");
    return STEP_RETRY;
  }
  u->is_request_open = true;
  u->has_begun = true;
  return STEP_OK;
}

sc_upload_result sc_upload_begin(sc_upload* upload,
                                 const sc_upload_config* config,
                                 const char* path, uint64_t total_bytes,
                                 char reason[SC_REASON_MAX]) {
  sc_upload* u = upload;
  memset(u, 0, sizeof *u);
  u->config = *config;
  u->total = total_bytes;
  const sc_target* target = config->target;
  if(sc_parse_url(target->url, &u->url, reason) != 0) {
    return SC_UPLOAD_FAILED;
  }
  size_t length = strlen(path);
  if(length == 0 || length >= sizeof u->wanted || path[0] == '/') {
    snprintf(reason, SC_REASON_MAX, "target: a bad path");
    return SC_UPLOAD_FAILED;
  }
  memcpy(u->wanted, path, length + 1);
  u->suffix = 1;
  if(target->user[0] != 0) {
    sc_basic_authorization(target->user, target->password, u->authorization,
                           sizeof u->authorization);
  }
  sc_upload_result r = SC_UPLOAD_FAILED;
  for(;;) {
    if(is_aborted(u)) {
      snprintf(reason, SC_REASON_MAX, "aborted");
      break;
    }
    begin_step step = begin_steps(u, reason);
    if(step == STEP_RETRY && wait_to_retry(u, reason)) continue;
    switch(step) {
      case STEP_OK:
        r = SC_UPLOAD_OK;
        break;
      case STEP_RETRY:
      case STEP_FAILED:
        r = SC_UPLOAD_FAILED;
        break;
      case STEP_FATAL:
        r = SC_UPLOAD_FATAL;
        break;
    }
    break;
  }
  u->failures = 0;
  if(r != SC_UPLOAD_OK) {
    disconnect(u);
    wipe_credentials(u);
  }
  return r;
}

/* a refused PUT: 412 is a file of that name that appeared after its
 * HEAD (If-None-Match kept it; not ours to delete), else judge's */
static sc_upload_result judge_put(sc_upload* u, int32_t status,
                                  char reason[SC_REASON_MAX]) {
  if(status != 412) return judge(status, "PUT", reason);
  snprintf(reason, SC_REASON_MAX, "target: %.200s appeared during the upload",
           u->path);
  u->has_begun = false;
  return SC_UPLOAD_FAILED;
}

/* resume=none: the segment streamed into the one open PUT; no retry,
 * but an answer that came before the body was read is the reason */
static sc_upload_result single_segment(sc_upload* u, uint64_t length,
                                       sc_upload_source* source, void* context,
                                       char reason[SC_REASON_MAX]) {
  uint64_t sent = 0;
  bool is_sent =
    u->is_request_open && send_body(u, length, source, context, &sent) == 0;
  if(is_sent) {
    u->acknowledged += length;
    return SC_UPLOAD_OK;
  }
  sc_http_response h;
  bool is_answered = u->is_request_open && read_early_answer(u, &h) == 0;
  disconnect(u);
  if(is_answered) return judge_put(u, h.status, reason);
  snprintf(reason, SC_REASON_MAX,
           "target: lost connection at %" PRIu64
           " B, no resume (server lacks partial PUT)",
           u->acknowledged + sent);
  return SC_UPLOAD_FAILED;
}

/* ---------------------------------------------------------------- TUS */

/* the line every TUS request carries */
#define TUS_RESUMABLE "Tus-Resumable: 1.0.0\r\n"
/* a TUS request's extra lines at their longest (the creation's base64
 * name) */
#define TUS_EXTRA_MAX 512

static bool is_same_host(const char* a, const char* b) {
  for(; *a != 0 && lower(*a) == lower(*b); a++, b++) continue;
  return *a == 0 && *b == 0;
}

/* url's path below origin's scheme, host and port when url has them and
 * is printable ("" for none), else NULL */
static const char* own_path(const sc_url* origin, const char* url) {
  sc_url other;
  const char* rest;
  char why[SC_REASON_MAX];
  memset(&other, 0, sizeof other);
  if(parse_origin(url, &other, &rest, why) != 0) return NULL;
  bool is_same = other.is_tls == origin->is_tls &&
                 other.port == origin->port &&
                 is_same_host(other.host, origin->host);
  if(is_same == false) return NULL;
  for(const char* c = rest; *c != 0; c++) {
    if(*c <= ' ' || *c > '~') return NULL;
  }
  return rest;
}

bool sc_webdav_same_origin(const char* connection_url, const char* url) {
  sc_url origin;
  char why[SC_REASON_MAX];
  if(sc_parse_url(connection_url, &origin, why) != 0) return false;
  return own_path(&origin, url) != NULL;
}

/* the request path of u->location (checked on the origin before) */
static const char* upload_path(const sc_upload* u) {
  const char* path = own_path(&u->url, u->location);
  return path == NULL || path[0] == 0 ? "/" : path;
}

/* "%XX" back to bytes (cut at capacity) */
static void decode_percent(const char* text, char* out, size_t capacity) {
  size_t at = 0;
  for(const char* c = text; *c != 0 && at + 1 < capacity; c++) {
    int32_t high = c[0] == '%' ? hex_digit(c[1]) : -1;
    int32_t low = high >= 0 ? hex_digit(c[2]) : -1;
    if(low >= 0) {
      out[at++] = (char)(high * 16 + low);
      c += 2;
    } else {
      out[at++] = *c;
    }
  }
  out[at] = 0;
}

/* u->location, the creation's Location, made absolute (a path against
 * the origin, a relative one against the collection the POST went to)
 * and on the connection's origin: 0, or -1 with reason (location
 * cleared) */
static int32_t resolve_location(sc_upload* u, char reason[SC_REASON_MAX]) {
  char raw[SC_UPLOAD_URL_MAX];
  memcpy(raw, u->location, sizeof raw);
  if(raw[0] == 0) {
    snprintf(reason, SC_REASON_MAX, "target: no upload URL (Location) on POST");
    return -1;
  }
  bool is_absolute =
    strncmp(raw, "http://", 7) == 0 || strncmp(raw, "https://", 8) == 0;
  bool is_default_port = u->url.port == (u->url.is_tls ? 443 : 80);
  char origin[160];
  snprintf(origin, sizeof origin, "%s://%s", u->url.is_tls ? "https" : "http",
           u->url.host);
  if(is_default_port == false) {
    size_t at = strlen(origin);
    snprintf(origin + at, sizeof origin - at, ":%u", (unsigned)u->url.port);
  }
  int n;
  if(is_absolute) {
    n = snprintf(u->location, sizeof u->location, "%s", raw);
  } else if(raw[0] == '/') {
    n = snprintf(u->location, sizeof u->location, "%s%s", origin, raw);
  } else {
    n = snprintf(u->location, sizeof u->location, "%s%s/%s", origin,
                 u->url.base, raw);
  }
  if(n < 0 || (size_t)n >= sizeof u->location) {
    u->location[0] = 0;
    snprintf(reason, SC_REASON_MAX, "target: the upload URL is too long");
    return -1;
  }
  if(own_path(&u->url, u->location) == NULL) {
    u->location[0] = 0;
    snprintf(reason, SC_REASON_MAX,
             "target: the upload URL is on another origin (not followed)");
    return -1;
  }
  return 0;
}

/* the creation POST for u->path's name and u->total bytes: STEP_OK with
 * *status (201: u->location the raw Location), else a lost step */
static begin_step tus_create(sc_upload* u, int32_t* status,
                             char reason[SC_REASON_MAX]) {
  char name[sizeof u->path], extra[TUS_EXTRA_MAX];
  decode_percent(u->path, name, sizeof name);
  int n = snprintf(extra, sizeof extra,
                   TUS_RESUMABLE "Upload-Length: %" PRIu64
                   "\r\nUpload-Metadata: filename ",
                   u->total);
  size_t at = n < 0 ? sizeof extra : (size_t)n;
  size_t need = (strlen(name) + 2) / 3 * 4 + 3;
  if(at + need >= sizeof extra) {
    snprintf(reason, SC_REASON_MAX, "target: a bad path");
    return STEP_FAILED;
  }
  base64(name, strlen(name), extra, sizeof extra, at);
  at = strlen(extra);
  snprintf(extra + at, sizeof extra - at, "\r\n");
  sc_http_response h;
  u->is_creating = true;
  int32_t rc = exchange_with(u, "POST", "", extra, 0, NULL, NULL, &h, reason);
  u->is_creating = false;
  if(rc != 0) return lost_step(rc);
  *status = h.status;
  return STEP_OK;
}

/* the free name, then its creation; a name taken at the creation (409,
 * 412): the next one */
static begin_step tus_steps(sc_upload* u, char reason[SC_REASON_MAX]) {
  for(;;) {
    begin_step picked = pick_name(u, reason);
    if(picked != STEP_OK || u->is_landed) return picked;
    int32_t status = 0;
    begin_step made = tus_create(u, &status, reason);
    if(made != STEP_OK) return made;
    if(status == 409 || status == 412) {
      u->suffix++;
      if(u->suffix <= last_suffix(u)) continue;
      snprintf(reason, SC_REASON_MAX, "target: %.200s exists", u->wanted);
      return STEP_FAILED;
    }
    if(is_2xx(status) == false) return judge_step(status, "POST", reason);
    if(resolve_location(u, reason) != 0) return STEP_FAILED;
    u->has_begun = true;
    return STEP_OK;
  }
}

/* the state both TUS calls start from: config, url, resume=tus; 0, or
 * -1 with reason. No credentials yet. */
static int32_t tus_start(sc_upload* u, const sc_upload_config* config,
                         uint64_t total_bytes, char reason[SC_REASON_MAX]) {
  memset(u, 0, sizeof *u);
  u->config = *config;
  u->total = total_bytes;
  u->is_tus = true;
  u->suffix = 1;
  if(config->target->resume != SC_RESUME_TUS) {
    snprintf(reason, SC_REASON_MAX, "target: not a tus connection");
    return -1;
  }
  return sc_parse_url(config->target->url, &u->url, reason);
}

static void tus_authorize(sc_upload* u) {
  const sc_target* target = u->config.target;
  if(target->user[0] != 0) {
    sc_basic_authorization(target->user, target->password, u->authorization,
                           sizeof u->authorization);
  }
}

static sc_upload_result as_result(begin_step step) {
  switch(step) {
    case STEP_OK:
      return SC_UPLOAD_OK;
    case STEP_FATAL:
      return SC_UPLOAD_FATAL;
    case STEP_RETRY:
    case STEP_FAILED:
      return SC_UPLOAD_FAILED;
  }
  return SC_UPLOAD_FAILED;
}

sc_upload_result sc_upload_tus_begin(sc_upload* upload,
                                     const sc_upload_config* config,
                                     const char* path, uint64_t total_bytes,
                                     char reason[SC_REASON_MAX]) {
  sc_upload* u = upload;
  if(tus_start(u, config, total_bytes, reason) != 0) return SC_UPLOAD_FAILED;
  size_t length = strlen(path);
  bool is_path_ok = length > 0 &&
                    length < sizeof u->wanted &&
                    strchr(path, '/') == NULL;
  if(is_path_ok == false || total_bytes == 0) {
    snprintf(reason, SC_REASON_MAX,
             is_path_ok ? "target: tus needs the size" : "target: a bad path");
    return SC_UPLOAD_FAILED;
  }
  memcpy(u->wanted, path, length + 1);
  tus_authorize(u);
  begin_step step = STEP_FAILED;
  for(;;) {
    if(is_aborted(u)) {
      snprintf(reason, SC_REASON_MAX, "aborted");
      step = STEP_FAILED;
      break;
    }
    step = tus_steps(u, reason);
    if(step == STEP_RETRY && wait_to_retry(u, reason)) continue;
    break;
  }
  u->failures = 0;
  sc_upload_result r = as_result(step);
  if(r == SC_UPLOAD_OK && u->is_landed) {
    u->acknowledged = u->config.landed_length;
    u->has_begun = true;
  }
  if(r != SC_UPLOAD_OK) {
    disconnect(u);
    wipe_credentials(u);
  }
  return r;
}

/* tus resume's finding: the HEAD's Upload-Offset against offset */
static sc_upload_result tus_offset(sc_upload* u, uint64_t offset,
                                   char reason[SC_REASON_MAX]) {
  sc_http_response h;
  int32_t rc = exchange_with(u, "HEAD", upload_path(u), TUS_RESUMABLE, 0, NULL,
                             NULL, &h, reason);
  if(rc != 0) return rc == -2 ? SC_UPLOAD_FATAL : SC_UPLOAD_FAILED;
  if(h.status == 404 || h.status == 410) {
    u->is_conflict = true;
    snprintf(reason, SC_REASON_MAX, "target: the upload is gone (%d)",
             (int)h.status);
    return SC_UPLOAD_FAILED;
  }
  if(is_2xx(h.status) == false) return judge(h.status, "HEAD", reason);
  if(u->total == 0 && h.upload_length > 0) u->total = (uint64_t)h.upload_length;
  int64_t there = h.upload_offset;
  uint64_t length = u->config.landed_length;
  bool is_within = there >= (int64_t)offset &&
                   (uint64_t)there <= offset + length &&
                   (uint64_t)there <= u->total;
  if(there < 0 || u->total == 0 || is_within == false) {
    u->is_conflict = true;
    snprintf(reason, SC_REASON_MAX,
             "target: the upload holds %" PRId64 " B, not the %" PRIu64
             " B sent before",
             there, offset);
    return SC_UPLOAD_FAILED;
  }
  /* bytes past offset: this segment's, from an earlier try (one writer
   * per upload URL, in order) */
  u->skip = (uint64_t)there - offset;
  u->acknowledged = (uint64_t)there;
  u->is_landed = length > 0 && u->skip == length;
  return SC_UPLOAD_OK;
}

sc_upload_result sc_upload_tus_resume(sc_upload* upload,
                                      const sc_upload_config* config,
                                      const char* upload_url,
                                      uint64_t total_bytes, uint64_t offset,
                                      char reason[SC_REASON_MAX]) {
  sc_upload* u = upload;
  if(tus_start(u, config, total_bytes, reason) != 0) return SC_UPLOAD_FAILED;
  bool is_own = strlen(upload_url) < sizeof u->location &&
                own_path(&u->url, upload_url) != NULL;
  if(is_own == false) {
    snprintf(reason, SC_REASON_MAX,
             "target: the upload URL is not on the connection's origin");
    return SC_UPLOAD_FAILED;
  }
  if(total_bytes > 0 && offset >= total_bytes) {
    snprintf(reason, SC_REASON_MAX, "target: a bad offset");
    return SC_UPLOAD_FAILED;
  }
  snprintf(u->location, sizeof u->location, "%s", upload_url);
  tus_authorize(u);
  sc_upload_result r = tus_offset(u, offset, reason);
  if(r != SC_UPLOAD_OK) {
    disconnect(u);
    wipe_credentials(u);
    return r;
  }
  u->has_begun = true;
  return SC_UPLOAD_OK;
}

/* a source past its first skip bytes */
typedef struct skipped_source {
  sc_upload_source* source;
  void* context;
  uint64_t skip;
} skipped_source;

static void from_skipped(void* context, uint64_t offset, uint8_t* buffer,
                         size_t length) {
  const skipped_source* s = context;
  s->source(s->context, s->skip + offset, buffer, length);
}

/* resume=tus: the segment (past a resume's skip) as one PATCH at the
 * upload's offset; no retry here (the relay's page retries, its resume
 * HEADs the offset) */
static sc_upload_result tus_segment(sc_upload* u, uint64_t length,
                                    sc_upload_source* source, void* context,
                                    char reason[SC_REASON_MAX]) {
  uint64_t skip = u->skip;
  if(skip > length || length - skip > u->total - u->acknowledged) {
    snprintf(reason, SC_REASON_MAX,
             "target: %" PRIu64 " B past the file's %" PRIu64 " B", length,
             u->total);
    return SC_UPLOAD_FAILED;
  }
  u->skip = 0;
  if(skip == length) return SC_UPLOAD_OK;
  char extra[TUS_EXTRA_MAX];
  snprintf(extra, sizeof extra,
           TUS_RESUMABLE "Upload-Offset: %" PRIu64
           "\r\nContent-Type: application/offset+octet-stream\r\n",
           u->acknowledged);
  skipped_source from = {source, context, skip};
  sc_http_response h;
  int32_t rc = exchange_with(u, "PATCH", upload_path(u), extra, length - skip,
                             from_skipped, &from, &h, reason);
  if(rc != 0) return rc == -2 ? SC_UPLOAD_FATAL : SC_UPLOAD_FAILED;
  if(is_fatal(h.status, reason)) return SC_UPLOAD_FATAL;
  if(h.status == 409) {
    u->is_conflict = true;
    snprintf(reason, SC_REASON_MAX,
             "target: 409 on PATCH (the upload is at another offset)");
    return SC_UPLOAD_FAILED;
  }
  if(is_2xx(h.status) == false) return judge(h.status, "PATCH", reason);
  u->acknowledged += length - skip;
  bool is_at =
    h.upload_offset < 0 || (uint64_t)h.upload_offset == u->acknowledged;
  if(is_at == false) {
    snprintf(reason, SC_REASON_MAX,
             "target: the upload is at %" PRId64 " B after PATCH, not %" PRIu64,
             h.upload_offset, u->acknowledged);
    return SC_UPLOAD_FAILED;
  }
  return SC_UPLOAD_OK;
}

sc_upload_result sc_upload_segment(sc_upload* upload, uint64_t length,
                                   sc_upload_source* source, void* context,
                                   char reason[SC_REASON_MAX]) {
  sc_upload* u = upload;
  if(is_aborted(u)) {
    disconnect(u);
    snprintf(reason, SC_REASON_MAX, "aborted");
    return SC_UPLOAD_FAILED;
  }
  if(u->has_begun && u->is_tus) {
    return tus_segment(u, length, source, context, reason);
  }
  if(u->has_begun == false || length > u->total - u->acknowledged) {
    snprintf(reason, SC_REASON_MAX,
             "target: %" PRIu64 " B past the file's %" PRIu64 " B", length,
             u->total);
    return SC_UPLOAD_FAILED;
  }
  if(u->is_single) return single_segment(u, length, source, context, reason);
  /* the first segment a plain PUT that never overwrites, the later ones
   * PUTs with Content-Range */
  bool is_first = u->acknowledged == 0;
  int64_t range_start = is_first ? -1 : (int64_t)u->acknowledged;
  for(;;) {
    sc_http_response h;
    char why[SC_REASON_MAX];
    bool is_new = is_first && u->is_first_tried == false;
    int32_t rc = exchange(u, "PUT", u->path, length, range_start, is_new,
                          source, context, &h, NULL, 0, why);
    if(is_first) u->is_first_tried = true;
    if(rc == -2) {
      memcpy(reason, why, SC_REASON_MAX);
      return SC_UPLOAD_FATAL;
    }
    bool is_answered = rc == 0;
    if(is_answered && is_2xx(h.status)) {
      u->acknowledged += length;
      u->failures = 0;
      return SC_UPLOAD_OK;
    }
    /* the name was taken after its HEAD: the next one, at once */
    if(is_answered && is_new && h.status == 412) {
      u->is_first_tried = false;
      u->suffix++;
      if(u->suffix > last_suffix(u) || name_path(u) != 0) {
        snprintf(reason, SC_REASON_MAX, "target: %.200s: no free name",
                 u->wanted);
        u->has_begun = false;
        return SC_UPLOAD_FAILED;
      }
      continue;
    }
    if(is_answered && is_fatal(h.status, reason)) return SC_UPLOAD_FATAL;
    /* a 5xx passes (501: the method is not there, which no wait mends) */
    bool is_transient =
      is_answered == false || (h.status >= 500 && h.status != 501);
    if(is_transient == false) return judge(h.status, "PUT", reason);
    if(is_answered) {
      snprintf(reason, SC_REASON_MAX, "target: %d on PUT", (int)h.status);
    } else {
      memcpy(reason, why, SC_REASON_MAX);
    }
    if(wait_to_retry(u, reason) == false) return SC_UPLOAD_FAILED;
  }
}

sc_upload_result sc_upload_end(sc_upload* upload, char reason[SC_REASON_MAX]) {
  sc_upload* u = upload;
  sc_upload_result r = SC_UPLOAD_OK;
  if(u->has_begun == false || u->acknowledged != u->total) {
    snprintf(reason, SC_REASON_MAX, "target: %" PRIu64 " of %" PRIu64 " B sent",
             u->acknowledged, u->total);
    r = SC_UPLOAD_FAILED;
  } else if(u->is_single && u->is_landed == false) {
    sc_http_response h;
    /* the body went into the socket, but the server dropped it before
     * its answer: as a lost connection, which the one PUT cannot resume */
    if(sc_http_read_response(u, false, &h, NULL, 0) != 0) {
      snprintf(reason, SC_REASON_MAX,
               "target: lost connection at %" PRIu64
               " B, no resume (server lacks partial PUT)",
               u->acknowledged);
      r = SC_UPLOAD_FAILED;
    } else if(is_2xx(h.status) == false) {
      r = judge_put(u, h.status, reason);
    }
  }
  if(r == SC_UPLOAD_OK) u->has_begun = false;
  disconnect(u);
  /* begun and failed: the caller's cancel deletes the file, then wipes */
  if(u->has_begun == false) wipe_credentials(u);
  return r;
}

/* resume's HEAD (never overwrite): path holds offset bytes, or up to
 * offset + landed_length whose bytes past offset are this segment's
 * first (an earlier try of it; all of it: is_landed); anything else is
 * not this upload's file: FAILED with is_conflict */
static sc_upload_result resumable(sc_upload* u, uint64_t offset,
                                  char reason[SC_REASON_MAX]) {
  sc_http_response h;
  int32_t rc = exchange(u, "HEAD", u->path, 0, -1, false, NULL, NULL, &h,
                        NULL, 0, reason);
  if(rc != 0) return rc == -2 ? SC_UPLOAD_FATAL : SC_UPLOAD_FAILED;
  if(h.status == 404) {
    u->is_conflict = true;
    snprintf(reason, SC_REASON_MAX, "target: %.200s is not there to resume",
             u->path);
    return SC_UPLOAD_FAILED;
  }
  if(is_2xx(h.status) == false) return judge(h.status, "HEAD", reason);
  int64_t size = h.content_length;
  if(size == (int64_t)offset) return SC_UPLOAD_OK;
  uint64_t length = u->config.landed_length;
  bool is_candidate = u->config.landed_source != NULL &&
                      size > (int64_t)offset &&
                      size <= (int64_t)(offset + length);
  if(is_candidate) {
    bool is_same = false;
    uint64_t there = (uint64_t)size - offset;
    rc = same_bytes(u, offset, there, &is_same, reason);
    if(rc != 0) return rc == -2 ? SC_UPLOAD_FATAL : SC_UPLOAD_FAILED;
    /* the rest of the segment written over its own first bytes */
    if(is_same && there < length) return SC_UPLOAD_OK;
    if(is_same) {
      u->is_landed = true;
      u->acknowledged = offset + length;
      return SC_UPLOAD_OK;
    }
  }
  u->is_conflict = true;
  if(size < 0) {
    snprintf(reason, SC_REASON_MAX,
             "target: %.200s: no size on HEAD, cannot resume", u->path);
  } else {
    snprintf(reason, SC_REASON_MAX,
             "target: %.120s holds %" PRId64 " B, not the %" PRIu64
             " B sent before: not overwritten", u->path, size, offset);
  }
  return SC_UPLOAD_FAILED;
}

sc_upload_result sc_upload_resume(sc_upload* upload,
                                  const sc_upload_config* config,
                                  const char* path, uint64_t total_bytes,
                                  uint64_t offset, char reason[SC_REASON_MAX]) {
  sc_upload* u = upload;
  memset(u, 0, sizeof *u);
  u->config = *config;
  u->total = total_bytes;
  const sc_target* target = config->target;
  if(target->resume != SC_RESUME_CONTENT_RANGE) {
    snprintf(reason, SC_REASON_MAX, "target: no partial PUT");
    return SC_UPLOAD_FAILED;
  }
  if(offset == 0 || offset >= total_bytes) {
    snprintf(reason, SC_REASON_MAX, "target: a bad offset");
    return SC_UPLOAD_FAILED;
  }
  if(sc_parse_url(target->url, &u->url, reason) != 0) {
    return SC_UPLOAD_FAILED;
  }
  size_t length = strlen(path);
  if(length == 0 || length >= sizeof u->wanted || path[0] == '/') {
    snprintf(reason, SC_REASON_MAX, "target: a bad path");
    return SC_UPLOAD_FAILED;
  }
  memcpy(u->wanted, path, length + 1);
  memcpy(u->path, path, length + 1);
  u->suffix = 1;
  if(target->user[0] != 0) {
    sc_basic_authorization(target->user, target->password, u->authorization,
                           sizeof u->authorization);
  }
  u->acknowledged = offset;
  u->is_first_tried = true;
  sc_upload_result r = resumable(u, offset, reason);
  if(r != SC_UPLOAD_OK) {
    disconnect(u);
    wipe_credentials(u);
    return r;
  }
  u->has_begun = true;
  return SC_UPLOAD_OK;
}

void sc_upload_release(sc_upload* upload) {
  sc_upload* u = upload;
  disconnect(u);
  u->has_begun = false;
  wipe_credentials(u);
}

void sc_upload_cancel(sc_upload* upload) {
  sc_upload* u = upload;
  /* a PUT still open cannot carry another request */
  if(u->is_request_open) disconnect(u);
  /* a TUS upload's file appears only whole: nothing to delete */
  if(u->has_begun && u->is_tus == false) {
    sc_http_response h;
    char why[SC_REASON_MAX];
    u->config.io_timeout_ms = CANCEL_TIMEOUT_MS;
    (void)exchange(u, "DELETE", u->path, 0, -1, false, NULL, NULL, &h, NULL, 0,
                   why);
  }
  u->has_begun = false;
  disconnect(u);
  wipe_credentials(u);
}

/* the probe's short bodies, from memory */
typedef struct text_source {
  const char* text;
} text_source;

static void from_text(void* context, uint64_t offset, uint8_t* buffer,
                      size_t length) {
  const text_source* t = context;
  memcpy(buffer, t->text + offset, length);
}

/* a plain PUT of text as the new probe file (If-None-Match: *); 0 with
 * its status, or -1 */
static int32_t put_text(sc_upload* u, const char* text, int32_t* status,
                        char reason[SC_REASON_MAX]) {
  text_source source = {text};
  sc_http_response h;
  if(exchange(u, "PUT", PROBE_PATH, strlen(text), -1, true, from_text,
              &source, &h, NULL, 0, reason) != 0) {
    return -1;
  }
  *status = h.status;
  return 0;
}

/* "efgh" at 4 by a PUT with Content-Range, then GET: *works when it
 * took and the file reads abcdefgh. 0, or -1 */
static int32_t try_partial(sc_upload* u, bool* works,
                           char reason[SC_REASON_MAX]) {
  text_source source = {"efgh"};
  sc_http_response h;
  char body[16];
  *works = false;
  if(exchange(u, "PUT", PROBE_PATH, 4, 4, false, from_text, &source, &h, NULL,
              0, reason) != 0) {
    return -1;
  }
  bool is_taken = is_2xx(h.status);
  if(exchange(u, "GET", PROBE_PATH, 0, -1, false, NULL, NULL, &h, body,
              sizeof body, reason) != 0) {
    return -1;
  }
  *works = is_taken && is_2xx(h.status) && strcmp(body, "abcdefgh") == 0;
  return 0;
}

/* an OPTIONS of the url's collection with Tus-Resumable: *is_tus when
 * the answer is TUS and its Tus-Extension lists creation (decision 18;
 * the size is always known, so no creation-defer-length). 0, or -1 */
static int32_t try_tus(sc_upload* u, bool* is_tus, char reason[SC_REASON_MAX]) {
  sc_http_response h;
  *is_tus = false;
  if(exchange_with(u, "OPTIONS", "", TUS_RESUMABLE, 0, NULL, NULL, &h,
                   reason) != 0) {
    return -1;
  }
  *is_tus = is_2xx(h.status) && h.is_tus && h.has_creation;
  return 0;
}

static sc_upload_result probe_steps(sc_upload* u, sc_resume_dialect* resume,
                                    char reason[SC_REASON_MAX]) {
  /* someone's file of the probe's name is left alone */
  sc_http_response h;
  int32_t rc = exchange(u, "HEAD", PROBE_PATH, 0, -1, false, NULL, NULL, &h,
                        NULL, 0, reason);
  if(rc != 0) return rc == -2 ? SC_UPLOAD_FATAL : SC_UPLOAD_FAILED;
  if(is_2xx(h.status)) {
    snprintf(reason, SC_REASON_MAX, "target: %s exists (remove it)",
             PROBE_PATH);
    return SC_UPLOAD_FAILED;
  }
  if(h.status != 404) return judge(h.status, "HEAD", reason);
  int32_t status;
  if(put_text(u, "abcd", &status, reason) != 0) return SC_UPLOAD_FAILED;
  if(is_fatal(status, reason)) return SC_UPLOAD_FATAL;
  if(is_2xx(status) == false) {
    snprintf(reason, SC_REASON_MAX, "target: PUT %d", (int)status);
    return SC_UPLOAD_FAILED;
  }
  bool works = false, is_tus = false;
  rc = try_partial(u, &works, reason);
  /* content-range first, else tus, else none */
  if(rc == 0 && works == false) rc = try_tus(u, &is_tus, reason);
  *resume = SC_RESUME_NONE;
  if(works) *resume = SC_RESUME_CONTENT_RANGE;
  if(is_tus) *resume = SC_RESUME_TUS;
  char why[SC_REASON_MAX];
  (void)exchange(u, "DELETE", PROBE_PATH, 0, -1, false, NULL, NULL, &h, NULL, 0,
                 why);
  return rc == 0 ? SC_UPLOAD_OK : SC_UPLOAD_FAILED;
}

sc_upload_result sc_webdav_probe(const sc_target* target, const sc_net_ops* net,
                                 sc_resume_dialect* resume,
                                 char reason[SC_REASON_MAX]) {
  sc_upload u;
  memset(&u, 0, sizeof u);
  u.config.target = target;
  u.config.net = net;
  u.config.io_timeout_ms = IO_TIMEOUT_MS;
  if(sc_parse_url(target->url, &u.url, reason) != 0) return SC_UPLOAD_FAILED;
  if(target->user[0] != 0) {
    sc_basic_authorization(target->user, target->password, u.authorization,
                           sizeof u.authorization);
  }
  sc_upload_result r = probe_steps(&u, resume, reason);
  disconnect(&u);
  /* the credentials do not stay on the stack */
  wipe_credentials(&u);
  return r;
}
