/* SPDX-License-Identifier: GPL-2.0-or-later */
/* http.h */
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif
#include "http.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h> /* after http.h's winsock2.h */
#include <ws2tcpip.h>
#endif

/* a reply up to this size goes out as one write (header and body) */
#define HTTP_ONE_WRITE_MAX 65536

static const char* reason(int code) {
  switch(code) {
    case 200:
      return "OK";
    case 202:
      return "Accepted";
    case 301:
      return "Moved Permanently";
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
    case 500:
      return "Internal Server Error";
    case 502:
      return "Bad Gateway";
    case 507:
      return "Insufficient Storage";
    case 503:
      return "Service Unavailable";
    default:
      return "Error";
  }
}

static int plain_send(http_conn* c, const char* b, size_t n) {
  int k = send(c->s, b, n > 65536 ? 65536 : (int)n, 0);
  return k <= 0 ? -1 : k;
}

static int plain_receive(http_conn* c, char* b, size_t n) {
  int k = recv(c->s, b, n > 65536 ? 65536 : (int)n, 0);
  return k < 0 ? -1 : k;
}

static int plain_receive_within(http_conn* c, char* b, size_t n,
                                uint32_t wait_ms) {
  fd_set readable;
  struct timeval wait;
  wait.tv_sec = (time_t)(wait_ms / 1000);
  wait.tv_usec = (suseconds_t)(wait_ms % 1000 * 1000);
  FD_ZERO(&readable);
  FD_SET(c->s, &readable);
  /* safe: the first argument is ignored on Windows */
  int ready = select((int)c->s + 1, &readable, NULL, NULL, &wait);
  if(ready == 0) return HTTP_NOTHING_YET;
  /* a signal broke the wait: nothing yet, the caller looks again */
  if(ready < 0) return errno == EINTR ? HTTP_NOTHING_YET : -1;
  return plain_receive(c, b, n);
}

static bool plain_closed(http_conn* c) {
  fd_set readable;
  struct timeval now = {0, 0};
  char b;
  FD_ZERO(&readable);
  FD_SET(c->s, &readable);
  /* safe: the first argument is ignored on Windows */
  if(select((int)c->s + 1, &readable, NULL, NULL, &now) <= 0) return false;
  return recv(c->s, &b, 1, MSG_PEEK) <= 0;
}

const http_io http_plain_io = {plain_send, plain_receive, plain_receive_within,
                               plain_closed};

bool http_peer_closed(http_conn* s) { return s->io->closed(s); }

int http_send_all(http_conn* s, const char* b, size_t n) {
  while(n) {
    int k = s->io->send(s, b, n);
    if(k <= 0) return -1;
    b += k;
    n -= (size_t)k;
  }
  return 0;
}

static int hexv(int c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/* %XX and (form) '+' -> s[0..n) decoded into out; -1 on a bad escape, a
 * NUL or overflow */
static int url_decode(const char* s, size_t n, int plus, char* out,
                      size_t cap) {
  size_t i, k = 0;
  for(i = 0; i < n; i++) {
    int c = (unsigned char)s[i];
    if(c == '%') {
      int h, l;
      if(i + 2 >= n) return -1;
      h = hexv(s[i + 1]);
      l = hexv(s[i + 2]);
      if(h < 0 || l < 0) return -1;
      c = h * 16 + l;
      i += 2;
    } else if(c == '+' && plus) {
      c = ' ';
    }
    if(!c || k + 1 >= cap) return -1;
    out[k++] = (char)c;
  }
  out[k] = 0;
  return 0;
}

int http_param(const char* qs, const char* key, char* out, size_t n) {
  size_t kl = strlen(key);
  const char* p = qs;
  while(p && *p) {
    const char *amp = strchr(p, '&'), *end = amp ? amp : p + strlen(p);
    if((size_t)(end - p) > kl && strncmp(p, key, kl) == 0 && p[kl] == '=')
      return url_decode(p + kl + 1, (size_t)(end - p - kl - 1), 1, out, n);
    p = amp ? amp + 1 : NULL;
  }
  return -1;
}

size_t json_esc(char* out, size_t n, const char* s) {
  size_t k = 0;
  if(n < 3) {
    if(n) out[0] = 0;
    return 0;
  }
  out[k++] = '"';
  for(; *s && k + 8 < n; s++) {
    unsigned char c = (unsigned char)*s;
    if(c == '"' || c == '\\') {
      out[k++] = '\\';
      out[k++] = (char)c;
    } else if(c < 0x20) {
      k += (size_t)snprintf(out + k, n - k, "\\u%04x", c);
    } else {
      out[k++] = (char)c;
    }
  }
  out[k++] = '"';
  out[k] = 0;
  return k;
}

/* the header's value (case-insensitive name) in head, or NULL */
static const char* header(const char* head, const char* name, char* out,
                          size_t n) {
  size_t nl = strlen(name);
  const char* p = strstr(head, "\r\n");
  while(p && p[2]) {
    const char *line = p + 2, *e = strstr(line, "\r\n");
    size_t i;
    if(!e) break;
    for(i = 0;
        i < nl &&
        line + i < e &&
        tolower((unsigned char)line[i]) == tolower((unsigned char)name[i]);
        i++);
    if(i == nl && line[nl] == ':') {
      const char* v = line + nl + 1;
      size_t m;
      while(*v == ' ' || *v == '\t') v++;
      m = (size_t)(e - v);
      if(m >= n) m = n - 1;
      memcpy(out, v, m);
      out[m] = 0;
      return out;
    }
    p = e;
  }
  return NULL;
}

/* Is name one of list's comma-separated items, ignoring case?
 * ("keep-alive, Upgrade" holds "upgrade") */
static bool has_item(const char* list, const char* name) {
  size_t length = strlen(name);
  const char* at = list;
  while(*at != 0) {
    while(*at == ' ' || *at == '\t' || *at == ',') at++;
    size_t i = 0;
    while(i < length &&
          at[i] != 0 &&
          tolower((unsigned char)at[i]) == tolower((unsigned char)name[i])) {
      i++;
    }
    char after = at[i];
    bool is_end = after == 0 || after == ',' || after == ' ' || after == '\t';
    if(i == length && is_end) return true;
    /* the rest of this item */
    while(*at != 0 && *at != ',') at++;
  }
  return false;
}

int http_read(http_req* r) {
  char head[8192], v[64], target[2560];
  size_t k = 0, have, want = 0;
  char *end = NULL, *q;
  long cl = 0;

  r->body = NULL;
  r->nbody = 0;
  r->last_event_id[0] = 0;
  r->if_none_match[0] = 0;
  r->range_from = -1;
  r->token[0] = 0;
  r->host[0] = 0;
  r->target[0] = 0;
  r->is_websocket = false;
  r->websocket_key[0] = 0;
  while(!end) {
    int got;
    if(k + 1 >= sizeof head) return 413;
    got = r->s->io->receive(r->s, head + k, sizeof head - 1 - k);
    if(got <= 0) return 400;
    k += (size_t)got;
    head[k] = 0;
    end = strstr(head, "\r\n\r\n");
  }
  if(sscanf(head, "%7s %2559s", r->method, target) != 2) return 400;
  snprintf(r->target, sizeof r->target, "%s", target);
  header(head, "Host", r->host, sizeof r->host);
  if(header(head, "Content-Length", v, sizeof v)) {
    char* e;
    cl = strtol(v, &e, 10);
    if(*e || cl < 0) return 400;
    if(cl > HTTP_BODY_MAX) return 413;
  }
  if(header(head, "Last-Event-ID", v, sizeof v))
    snprintf(r->last_event_id, sizeof r->last_event_id, "%.23s", v);
  if(header(head, "Range", v, sizeof v) && strncmp(v, "bytes=", 6) == 0) {
    char* end;
    long from = strtol(v + 6, &end, 10);
    if(end != v + 6 && *end == '-' && !end[1] && from >= 0)
      r->range_from = from;
  }
  if(header(head, "If-None-Match", v, sizeof v))
    snprintf(r->if_none_match, sizeof r->if_none_match, "%.47s", v);
  q = strchr(target, '?');
  snprintf(r->query, sizeof r->query, "%s", q ? q + 1 : "");
  if(header(head, "X-Sancho-Token", v, sizeof v))
    snprintf(r->token, sizeof r->token, "%s", v);
  else if(http_param(r->query, "token", r->token, sizeof r->token))
    r->token[0] = 0;
  char upgrade[64], connection[128], version[8];
  if(header(head, "Sec-WebSocket-Key", v, sizeof v) &&
     strlen(v) < sizeof r->websocket_key) {
    snprintf(r->websocket_key, sizeof r->websocket_key, "%s", v);
  }
  r->is_websocket =
    header(head, "Upgrade", upgrade, sizeof upgrade) != NULL &&
    has_item(upgrade, "websocket") &&
    header(head, "Connection", connection, sizeof connection) != NULL &&
    has_item(connection, "upgrade") &&
    header(head, "Sec-WebSocket-Version", version, sizeof version) != NULL &&
    strcmp(version, "13") == 0 &&
    r->websocket_key[0] != 0;
  if(url_decode(target, q ? (size_t)(q - target) : strlen(target), 0, r->path,
                sizeof r->path))
    return 400;

  want = (size_t)cl;
  r->body = malloc(want + 1);
  if(!r->body) return 500;
  have = k - (size_t)(end + 4 - head);
  if(have > want) have = want;
  memcpy(r->body, end + 4, have);
  while(have < want) {
    int got = r->s->io->receive(r->s, r->body + have, want - have);
    if(got <= 0) return 400;
    have += (size_t)got;
  }
  r->body[want] = 0;
  r->nbody = want;
  return 0;
}

void http_free(http_req* r) {
  free(r->body);
  r->body = NULL;
}

void http_send(http_conn* s, int code, const char* type, const char* body,
               size_t n) {
  char header[256];
  char* message;
  int header_length =
    snprintf(header, sizeof header,
             "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n"
             "Content-Length: %lu\r\nCache-Control: no-store\r\n"
             "Connection: close\r\n\r\n",
             code, reason(code), type, (unsigned long)n);
  if(header_length < 0 || (size_t)header_length >= sizeof header) return;
  /* header and body in one buffer: one segment for a small reply */
  if(n > 0 && n <= HTTP_ONE_WRITE_MAX) {
    message = malloc((size_t)header_length + n);
    if(message != NULL) {
      memcpy(message, header, (size_t)header_length);
      memcpy(message + header_length, body, n);
      http_send_all(s, message, (size_t)header_length + n);
      free(message);
      return;
    }
  }
  if(http_send_all(s, header, (size_t)header_length) == 0 && n)
    http_send_all(s, body, n);
}

void http_json(http_conn* s, int code, const char* fmt, ...) {
  static const size_t cap = 256 * 1024;
  char* b = malloc(cap);
  va_list ap;
  int n;
  if(!b) return;
  va_start(ap, fmt);
  n = vsnprintf(b, cap, fmt, ap);
  va_end(ap);
  if(n < 0 || (size_t)n >= cap)
    http_send(s, 500, "application/json", "{\"error\":\"too long\"}", 20);
  else
    http_send(s, code, "application/json", b, (size_t)n);
  free(b);
}

void http_error(http_conn* s, int code, const char* msg) {
  char m[600];
  json_esc(m, sizeof m, msg);
  http_json(s, code, "{\"error\":%s}", m);
}

static const char* mime(const char* path) {
  static const char* const map[][2] = {
    {".html", "text/html; charset=utf-8"},
    {".js", "text/javascript"},
    {".css", "text/css"},
    {".png", "image/png"},
    {".jpg", "image/jpeg"},
    {".wasm", "application/wasm"},
    {".json", "application/json"},
    {".txt", "text/plain; charset=utf-8"},
    {".job", "text/plain; charset=utf-8"},
    {".print", "text/plain; charset=utf-8"},
  };
  const char* dot = strrchr(path, '.');
  size_t i;
  for(i = 0; dot && i < sizeof map / sizeof map[0]; i++)
    if(strcmp(dot, map[i][0]) == 0) return map[i][1];
  return "application/octet-stream";
}

FILE* http_fopen_read(const char* path) {
#ifdef _WIN32
  /* fopen does not share delete: a reader would make the writer's
   * MoveFileEx over path fail (sharing violation) */
  HANDLE h = CreateFileA(path, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  int fd;
  FILE* f;
  if(h == INVALID_HANDLE_VALUE) return NULL;
  fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
  if(fd < 0) {
    CloseHandle(h);
    return NULL;
  }
  f = _fdopen(fd, "rb");
  if(!f) _close(fd); /* closes h too */
  return f;
#else
  return fopen(path, "rb");
#endif
}

/* path with cache headers ("Cache-Control: ...\r\n" + more); from >= 0:
 * a range from there (http_file_from) */
static void send_file(http_conn* s, const char* path, const char* cache,
                      long from) {
  char h[500], buf[65536], rng[100] = "";
  FILE* f = http_fopen_read(path);
  long n, len;
  size_t got;
  int k;
  if(!f || fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0) {
    if(f) fclose(f);
    http_error(s, 404, "no such file");
    return;
  }
  len = n;
  if(from >= 0) {
    if(from >= n) {
      fclose(f);
      k = snprintf(h, sizeof h,
                   "HTTP/1.1 416 Range Not Satisfiable"
                   "\r\nContent-Range: bytes */%ld\r\n"
                   "Content-Length: 0\r\n%sConnection: close\r\n\r\n",
                   n, cache);
      http_send_all(s, h, (size_t)k);
      return;
    }
    len = n - from < HTTP_RANGE_MAX ? n - from : HTTP_RANGE_MAX;
    snprintf(rng, sizeof rng, "Content-Range: bytes %ld-%ld/%ld\r\n", from,
             from + len - 1, n);
  }
  if(fseek(f, from >= 0 ? from : 0, SEEK_SET)) {
    fclose(f);
    http_error(s, 404, "no such file");
    return;
  }
  k = snprintf(h, sizeof h,
               "HTTP/1.1 %s\r\nContent-Type: %s\r\n"
               "Content-Length: %ld\r\n%s%sConnection: close\r\n\r\n",
               from >= 0 ? "206 Partial Content" : "200 OK", mime(path), len,
               rng, cache);
  /* the header and the file's first bytes in one write */
  memcpy(buf, h, (size_t)k);
  got = fread(
    buf + k, 1,
    len < (long)(sizeof buf - (size_t)k) ? (size_t)len : sizeof buf - (size_t)k,
    f);
  len -= (long)got;
  if(http_send_all(s, buf, (size_t)k + got) == 0)
    while(len > 0 &&
          (got = fread(buf, 1,
                       len < (long)sizeof buf ? (size_t)len : sizeof buf, f)) >
            0) {
      len -= (long)got;
      if(http_send_all(s, buf, got)) break;
    }
  fclose(f);
}

void http_file(http_conn* s, const char* path) {
  send_file(s, path, "Cache-Control: no-store\r\n", -1);
}

void http_file_from(http_conn* s, const char* path, long from) {
  send_file(s, path, "Cache-Control: no-store\r\n", from);
}

void http_static(http_conn* s, const char* path, const char* inm) {
  char tag[48], cache[120];
  struct stat st;
  if(stat(path, &st) || !S_ISREG(st.st_mode)) {
    http_error(s, 404, "no such file");
    return;
  }
  snprintf(tag, sizeof tag, "\"%lx-%lx\"", (unsigned long)st.st_size,
           (unsigned long)st.st_mtime);
  snprintf(cache, sizeof cache, "Cache-Control: no-cache\r\nETag: %s\r\n", tag);
  if(inm && strcmp(inm, tag) == 0) {
    char h[200];
    int k = snprintf(h, sizeof h,
                     "HTTP/1.1 304 Not Modified\r\n%s"
                     "Connection: close\r\n\r\n",
                     cache);
    http_send_all(s, h, (size_t)k);
    return;
  }
  send_file(s, path, cache, -1);
}

void http_redirect(http_conn* s, const char* location) {
  char h[3072];
  int k = snprintf(h, sizeof h,
                   "HTTP/1.1 301 %s\r\nLocation: %s\r\n"
                   "Content-Length: 0\r\nConnection: close\r\n\r\n",
                   reason(301), location);
  if(k < 0 || (size_t)k >= sizeof h) return;
  http_send_all(s, h, (size_t)k);
}

int http_sse_head(http_conn* s) {
  static const char h[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/event-stream\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n\r\n";
  return http_send_all(s, h, sizeof h - 1);
}

void http_sse_limits(http_conn* s, unsigned long limit_ms) {
#ifdef _WIN32
  DWORD ms = (DWORD)limit_ms;
  setsockopt(s->s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&ms, sizeof ms);
#ifdef TCP_MAXRT
  {
    /* seconds, at least 1 */
    DWORD seconds = (DWORD)(limit_ms / 1000 > 0 ? limit_ms / 1000 : 1);
    setsockopt(s->s, IPPROTO_TCP, TCP_MAXRT, (const char*)&seconds,
               sizeof seconds);
  }
#endif
#else
  struct timeval tv;
  tv.tv_sec = (time_t)(limit_ms / 1000);
  tv.tv_usec = (suseconds_t)(limit_ms % 1000 * 1000);
  setsockopt(s->s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef TCP_USER_TIMEOUT
  {
    unsigned int ms = (unsigned int)limit_ms;
    setsockopt(s->s, IPPROTO_TCP, TCP_USER_TIMEOUT, &ms, sizeof ms);
  }
#endif
#endif
}
