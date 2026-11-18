/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A WebDAV server in the test's own process, behind sc_net_ops: requests
 * are parsed as they are sent, answered into a receive buffer. Files in
 * memory. Switches: the partial-update dialect, a password, a drop (the
 * connection fails once the stored file reaches drop_at bytes), a status
 * forced on the next PUT, and a refusal of connections for a while
 * after the drop (the server away). The clock is virtual: sleep_ms moves it.
 * More: Connection: close on every answer (the connection then closes),
 * a status answered to the next PUT's head before its body (the
 * body then refused), If-None-Match: * (412 over an existing file), a
 * file that appears once its HEAD answered 404 (another client), and a
 * connect refused for good (-2). A HEAD answers the file's size as its
 * Content-Length; a GET streams the file, a Range one (bytes=a-b) the
 * range with 206. Dialect tus (decision 18, as oCIS/OpenCloud): OPTIONS
 * answers Tus-Resumable and Tus-Extension creation,creation-with-upload,
 * checksum,expiration (no creation-defer-length); a POST to a
 * collection with Upload-Length and Upload-Metadata filename creates an
 * upload whose Location is outside the WebDAV path (tus_origin +
 * "/data/<n>"; 409 when the name exists, or once tus_conflict); PATCH
 * appends at Upload-Offset (409 at another); HEAD of the upload answers
 * Upload-Offset; the file appears whole at its name once the last byte
 * came. A Content-Range PUT is refused (501). */
#ifndef FAKE_DAV_H
#define FAKE_DAV_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_net.h"
#include "sc_target.h"

#define DAV_FILES 16
#define DAV_UPLOADS 4
#define DAV_FILE_MAX (4u << 20)
typedef struct dav_file {
  char path[256];
  uint8_t* bytes;
  uint32_t length;
  bool is_folder;
} dav_file;

/* a TUS upload: its bytes in the file at data, landing at name */
typedef struct dav_upload {
  char data[64], name[256];
  uint32_t length;
} dav_upload;

typedef struct fake_dav {
  sc_resume_dialect dialect;
  /* tus: the Location's origin ("": none, a path); uploads made */
  const char* tus_origin;
  bool tus_conflict;
  dav_upload uploads[DAV_UPLOADS];
  uint32_t upload_count;
  /* tus: the request's Upload-Length, Upload-Offset (-1 none) and
   * metadata filename (decoded) */
  int64_t upload_length, upload_offset;
  char filename[256];
  /* a PATCH at another offset than its upload's: drained, 409 */
  bool is_offset_wrong;
  /* "Basic ..." wanted; NULL: none */
  const char* authorization;
  dav_file files[DAV_FILES];
  /* 0: never; else once */
  uint32_t drop_at;
  /* 0: none; on the next PUT */
  int32_t force_status;
  /* connect fails for this long after the drop */
  uint32_t away_ms;
  uint32_t away_until_ms;
  uint32_t now_ms;
  bool is_connected;
  /* every answer with Connection: close; the connection closes once
   * it is read */
  bool is_close;
  /* 0: none; answered to the next PUT's head, its body refused */
  int32_t early_status;
  /* the body is refused (after an early answer) */
  bool is_send_shut;
  /* NULL: none; this path appears once a HEAD of it answered 404 */
  const char* appear;
  /* NULL: none; every connect refused with it (-2) */
  const char* refuse_for_good;
  /* the request carries If-None-Match: * and its file exists: 412 */
  bool is_precondition_failed;
  /* the request being received */
  char head[4096];
  size_t head_length;
  bool has_head;
  uint64_t body_wanted, body_got;
  char method[16], path[256];
  int64_t range_start;
  /* a GET's Range: bytes=get_from-get_to; get_from -1: none */
  int64_t get_from, get_to;
  /* the response not yet received: the head (and a short body), then
   * stream_length bytes of a file */
  char reply[512];
  size_t reply_length, reply_at;
  const uint8_t* stream;
  size_t stream_length, stream_at;
  uint32_t requests, connects;
} fake_dav;

static dav_file* dav_find(fake_dav* d, const char* path) {
  for(uint32_t i = 0; i < DAV_FILES; i++) {
    if(d->files[i].path[0] != 0 && strcmp(d->files[i].path, path) == 0) {
      return &d->files[i];
    }
  }
  return NULL;
}

/* the file buffers back to the heap (the end of a case) */
static void dav_free(fake_dav* d) {
  for(uint32_t i = 0; i < DAV_FILES; i++) {
    free(d->files[i].bytes);
    d->files[i].bytes = NULL;
    d->files[i].path[0] = 0;
  }
}

static dav_file* dav_make(fake_dav* d, const char* path) {
  dav_file* f = dav_find(d, path);
  for(uint32_t i = 0; f == NULL && i < DAV_FILES; i++) {
    if(d->files[i].path[0] == 0) f = &d->files[i];
  }
  if(f == NULL) {
    fprintf(stderr, "fake_dav: more than %d files\n", DAV_FILES);
    exit(1);
  }
  snprintf(f->path, sizeof f->path, "%s", path);
  if(f->bytes == NULL) f->bytes = malloc(DAV_FILE_MAX);
  return f;
}

/* the head with Content-Length length and extra lines; body (short)
 * after it */
static void dav_answer_with(fake_dav* d, int status, size_t length,
                            const char* extra, const char* body) {
  d->reply_length = (size_t)snprintf(
    d->reply, sizeof d->reply,
    "HTTP/1.1 %d X\r\nContent-Length: %zu\r\n%s%s\r\n%s", status, length,
    extra, d->is_close ? "Connection: close\r\n" : "", body);
  d->reply_at = 0;
  d->stream = NULL;
  d->stream_length = d->stream_at = 0;
}

static void dav_answer_sized(fake_dav* d, int status, size_t length,
                             const char* body) {
  dav_answer_with(d, status, length, "", body);
}

static void dav_answer(fake_dav* d, int status, const char* body) {
  dav_answer_sized(d, status, strlen(body), body);
}

static dav_upload* dav_upload_at(fake_dav* d, const char* data) {
  for(uint32_t i = 0; i < d->upload_count; i++) {
    if(strcmp(d->uploads[i].data, data) == 0) return &d->uploads[i];
  }
  return NULL;
}

/* a header's value (after "\r\n<name>: "), NULL: none */
static const char* dav_header(const fake_dav* d, const char* name) {
  char key[64];
  snprintf(key, sizeof key, "\r\n%s: ", name);
  const char* at = strstr(d->head, key);
  return at != NULL ? at + strlen(key) : NULL;
}

/* base64 text (to its first space or CR) into out */
static void dav_unbase64(const char* text, char* out, size_t capacity) {
  static const char ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  uint32_t bits = 0, n = 0;
  size_t at = 0;
  for(; *text != 0 && *text != '\r' && *text != '=' && *text != ' '; text++) {
    const char* c = strchr(ALPHABET, *text);
    if(c == NULL) break;
    bits = bits << 6 | (uint32_t)(c - ALPHABET);
    n += 6;
    if(n >= 8 && at + 1 < capacity) {
      n -= 8;
      out[at++] = (char)(bits >> n & 0xff);
    }
  }
  out[at] = 0;
}

/* the head is in: method, path, length, range */
static void dav_read_head(fake_dav* d) {
  sscanf(d->head, "%15s %255s", d->method, d->path);
  const char* length = strstr(d->head, "Content-Length: ");
  d->body_wanted = length != NULL ? strtoull(length + 16, NULL, 10) : 0;
  d->body_got = 0;
  d->range_start = -1;
  const char* range = strstr(d->head, "Content-Range: bytes ");
  if(range != NULL) {
    d->range_start = strtoll(strpbrk(range, "0123456789"), NULL, 10);
  }
  d->get_from = -1;
  const char* get = strstr(d->head, "\r\nRange: bytes=");
  if(get != NULL) {
    char* end;
    d->get_from = strtoll(get + 15, &end, 10);
    d->get_to = strtoll(end + 1, NULL, 10);
  }
  const char* value = dav_header(d, "Upload-Length");
  d->upload_length = value != NULL ? strtoll(value, NULL, 10) : -1;
  value = dav_header(d, "Upload-Offset");
  d->upload_offset = value != NULL ? strtoll(value, NULL, 10) : -1;
  d->filename[0] = 0;
  value = dav_header(d, "Upload-Metadata");
  if(value != NULL && strncmp(value, "filename ", 9) == 0) {
    dav_unbase64(value + 9, d->filename, sizeof d->filename);
  }
  /* a PATCH writes into its upload's bytes at Upload-Offset */
  d->is_offset_wrong = false;
  if(strcmp(d->method, "PATCH") == 0) {
    dav_upload* u = dav_upload_at(d, d->path);
    dav_file* f = dav_find(d, d->path);
    d->is_offset_wrong = u == NULL || f == NULL ||
                         d->upload_offset != (int64_t)f->length;
    d->range_start = d->upload_offset;
  }
  d->has_head = true;
}

static bool dav_is_write(const fake_dav* d) {
  return strcmp(d->method, "PUT") == 0 || strcmp(d->method, "PATCH") == 0;
}

/* the name as the relay sends it: all but the unreserved as %XX */
static void dav_encode(const char* name, char* out, size_t capacity) {
  static const char HEX[] = "0123456789ABCDEF";
  size_t at = 0;
  for(const unsigned char* c = (const unsigned char*)name;
      *c != 0 && at + 4 < capacity; c++) {
    bool is_plain = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                    (*c >= '0' && *c <= '9') || strchr("-._~", *c) != NULL;
    if(is_plain) {
      out[at++] = (char)*c;
      continue;
    }
    out[at++] = '%';
    out[at++] = HEX[*c >> 4];
    out[at++] = HEX[*c & 15];
  }
  out[at] = 0;
}

static const char TUS_HEAD[] = "Tus-Resumable: 1.0.0\r\n";

/* tus: OPTIONS, the creation POST, a HEAD of an upload; true when it
 * answered */
static bool dav_tus(fake_dav* d) {
  if(d->dialect != SC_RESUME_TUS) return false;
  char extra[384];
  if(strcmp(d->method, "OPTIONS") == 0) {
    dav_answer_with(d, 204, 0,
                    "Tus-Resumable: 1.0.0\r\nTus-Version: 1.0.0\r\n"
                    "Tus-Extension: creation,creation-with-upload,checksum,"
                    "expiration\r\nTus-Checksum-Algorithm: md5,sha1,crc32\r\n",
                    "");
    return true;
  }
  dav_upload* u = dav_upload_at(d, d->path);
  if(strcmp(d->method, "HEAD") == 0 && u != NULL) {
    dav_file* f = dav_find(d, d->path);
    snprintf(extra, sizeof extra,
             "%sUpload-Offset: %u\r\nUpload-Length: %u\r\n"
             "Cache-Control: no-store\r\n",
             TUS_HEAD, f != NULL ? f->length : 0, u->length);
    dav_answer_with(d, 200, 0, extra, "");
    return true;
  }
  if(strcmp(d->method, "POST") != 0) return false;
  size_t length = strlen(d->path);
  if(length == 0 || d->path[length - 1] != '/' || d->upload_length < 0 ||
     d->filename[0] == 0 || d->upload_count == DAV_UPLOADS) {
    dav_answer(d, 400, "");
    return true;
  }
  char name[256], encoded[200];
  dav_encode(d->filename, encoded, sizeof encoded);
  snprintf(name, sizeof name, "%s%s", d->path, encoded);
  if(dav_find(d, name) != NULL || d->tus_conflict) {
    d->tus_conflict = false;
    dav_answer(d, 409, "");
    return true;
  }
  u = &d->uploads[d->upload_count];
  snprintf(u->data, sizeof u->data, "/data/%u", (unsigned)++d->upload_count);
  snprintf(u->name, sizeof u->name, "%s", name);
  u->length = (uint32_t)d->upload_length;
  dav_make(d, u->data)->length = 0;
  snprintf(extra, sizeof extra, "%sLocation: %s%s\r\n", TUS_HEAD,
           d->tus_origin != NULL ? d->tus_origin : "", u->data);
  dav_answer_with(d, 201, 0, extra, "");
  return true;
}

/* a PATCH's end: Upload-Offset; the whole upload lands at its name */
static void dav_patched(fake_dav* d) {
  dav_upload* u = dav_upload_at(d, d->path);
  dav_file* f = dav_find(d, d->path);
  char extra[128];
  snprintf(extra, sizeof extra, "%sUpload-Offset: %u\r\n", TUS_HEAD,
           f->length);
  if(f->length == u->length) {
    dav_file* g = dav_make(d, u->name);
    f = dav_find(d, d->path);
    memcpy(g->bytes, f->bytes, f->length);
    g->length = f->length;
  }
  dav_answer_with(d, 204, 0, extra, "");
}

/* a whole request: stored and answered (the dialect's rules) */
static void dav_finish(fake_dav* d) {
  d->requests++;
  d->has_head = false;
  d->head_length = 0;
  bool is_auth_ok =
    d->authorization == NULL || strstr(d->head, d->authorization) != NULL;
  if(is_auth_ok == false) {
    dav_answer(d, 401, "");
    return;
  }
  if(dav_is_write(d) && d->is_precondition_failed) {
    dav_answer(d, 412, "");
    return;
  }
  if(d->is_offset_wrong) {
    dav_answer(d, 409, "");
    return;
  }
  if(dav_is_write(d) && d->force_status != 0) {
    int status = d->force_status;
    d->force_status = 0;
    dav_answer(d, status, "");
    return;
  }
  if(dav_tus(d)) return;
  if(strcmp(d->method, "PATCH") == 0) {
    dav_patched(d);
    return;
  }
  dav_file* f = dav_find(d, d->path);
  if(strcmp(d->method, "HEAD") == 0) {
    dav_answer_sized(d, f ? 200 : 404, f ? f->length : 0, "");
    if(f == NULL && d->appear != NULL && strcmp(d->appear, d->path) == 0) {
      dav_make(d, d->path)->length = 0;
      d->appear = NULL;
    }
    return;
  }
  if(strcmp(d->method, "MKCOL") == 0) {
    if(f != NULL) {
      dav_answer(d, 405, "");
      return;
    }
    dav_make(d, d->path)->is_folder = true;
    dav_answer(d, 201, "");
    return;
  }
  if(strcmp(d->method, "DELETE") == 0) {
    if(f == NULL) {
      dav_answer(d, 404, "");
      return;
    }
    f->path[0] = 0;
    f->length = 0;
    dav_answer(d, 204, "");
    return;
  }
  if(strcmp(d->method, "GET") == 0) {
    if(f == NULL) {
      dav_answer(d, 404, "");
      return;
    }
    uint64_t from = 0, length = f->length;
    bool is_range = d->get_from >= 0 && d->get_from < (int64_t)f->length;
    if(is_range) {
      from = (uint64_t)d->get_from;
      uint64_t to = d->get_to < (int64_t)f->length ? (uint64_t)d->get_to
                                                   : f->length - 1u;
      length = to + 1 - from;
    }
    dav_answer_sized(d, is_range ? 206 : 200, (size_t)length, "");
    d->stream = f->bytes + from;
    d->stream_length = (size_t)length;
    return;
  }
  if(strcmp(d->method, "PUT") != 0) {
    dav_answer(d, 405, "");
    return;
  }
  bool is_partial = d->range_start >= 0;
  if(is_partial && d->dialect != SC_RESUME_CONTENT_RANGE) {
    dav_answer(d, 501, "");
    return;
  }
  dav_answer(d, f != NULL && is_partial ? 204 : 201, "");
}

static int32_t dav_connect(void* c, const char* host, uint16_t port, bool tls,
                           bool lan, uint32_t t, char r[SC_REASON_MAX]) {
  fake_dav* d = c;
  (void)host;
  (void)port;
  (void)tls;
  (void)lan;
  (void)t;
  d->connects++;
  if(d->refuse_for_good != NULL) {
    snprintf(r, SC_REASON_MAX, "%s", d->refuse_for_good);
    return -2;
  }
  if(d->now_ms < d->away_until_ms) {
    snprintf(r, SC_REASON_MAX, "connection refused");
    return -1;
  }
  d->is_connected = true;
  d->is_send_shut = false;
  d->has_head = false;
  d->head_length = 0;
  d->reply_length = d->reply_at = 0;
  d->stream = NULL;
  d->stream_length = d->stream_at = 0;
  return 0;
}

/* The body bytes are stored as they arrive, so a drop leaves a partial
 * file. A plain PUT truncates first; a partial update writes at
 * range_start. */
static int32_t dav_send(void* c, const uint8_t* bytes, size_t length,
                        uint32_t t) {
  fake_dav* d = c;
  (void)t;
  for(size_t i = 0; i < length; i++) {
    if(d->is_connected == false || d->is_send_shut) return -1;
    if(d->has_head == false) {
      if(d->head_length + 1 >= sizeof d->head) return -1;
      d->head[d->head_length++] = (char)bytes[i];
      d->head[d->head_length] = 0;
      if(d->head_length >= 4 &&
         strcmp(d->head + d->head_length - 4, "\r\n\r\n") == 0) {
        dav_read_head(d);
        d->is_precondition_failed =
          dav_is_write(d) &&
          strstr(d->head, "If-None-Match: *\r\n") != NULL &&
          dav_find(d, d->path) != NULL;
        if(dav_is_write(d) && d->early_status != 0) {
          d->requests++;
          dav_answer(d, d->early_status, "");
          d->early_status = 0;
          d->has_head = false;
          d->head_length = 0;
          d->is_send_shut = true;
          continue;
        }
        if(dav_is_write(d) &&
           d->range_start < 0 &&
           d->is_precondition_failed == false &&
           d->is_offset_wrong == false) {
          dav_make(d, d->path)->length = 0;
        }
        if(d->body_wanted == 0) dav_finish(d);
      }
      continue;
    }
    if(d->is_precondition_failed || d->is_offset_wrong) {
      if(++d->body_got == d->body_wanted) dav_finish(d);
      continue;
    }
    dav_file* f = dav_make(d, d->path);
    uint64_t at =
      (d->range_start >= 0 ? (uint64_t)d->range_start : 0) + d->body_got;
    bool is_stored = d->dialect != SC_RESUME_NONE || d->range_start < 0;
    if(is_stored && at < DAV_FILE_MAX) {
      f->bytes[at] = bytes[i];
      if(at + 1 > f->length) f->length = (uint32_t)(at + 1);
    }
    d->body_got++;
    if(d->drop_at != 0 && f->length >= d->drop_at) {
      d->drop_at = 0;
      d->is_connected = false;
      d->away_until_ms = d->now_ms + d->away_ms;
      return -1;
    }
    if(d->body_got == d->body_wanted) dav_finish(d);
  }
  return 0;
}

static int32_t dav_receive(void* c, uint8_t* bytes, size_t capacity,
                           uint32_t t) {
  fake_dav* d = c;
  (void)t;
  if(d->is_connected == false) return -1;
  size_t left = d->reply_length - d->reply_at;
  size_t n = 0;
  if(left > 0) {
    n = left < capacity ? left : capacity;
    memcpy(bytes, d->reply + d->reply_at, n);
    d->reply_at += n;
  } else {
    left = d->stream_length - d->stream_at;
    if(left == 0) return -1;
    n = left < capacity ? left : capacity;
    memcpy(bytes, d->stream + d->stream_at, n);
    d->stream_at += n;
  }
  /* Connection: close, or an early answer: closed once it is read */
  bool is_read =
    d->reply_at == d->reply_length && d->stream_at == d->stream_length;
  if(is_read && (d->is_close || d->is_send_shut)) d->is_connected = false;
  return (int32_t)n;
}

static void dav_close(void* c) { ((fake_dav*)c)->is_connected = false; }
static uint32_t dav_now(void* c) { return ((fake_dav*)c)->now_ms; }
static void dav_sleep(void* c, uint32_t ms) { ((fake_dav*)c)->now_ms += ms; }

static sc_net_ops dav_ops(fake_dav* d) {
  sc_net_ops ops = {d,         dav_connect, dav_send, dav_receive,
                    dav_close, dav_now,     dav_sleep};
  return ops;
}
#endif
