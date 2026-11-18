/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_webdav over the in-process fake server (fake_dav.h): url parse,
 * Basic auth and the response reader; the upload in both dialects and
 * without, drops and resume, the give-up, fatal statuses and the
 * probe. */
#include <string.h>

#include "fake_dav.h"
#include "sc_webdav.h"
#include "test/ftest.h"

static void test_url(void) {
  sc_url u;
  char r[SC_REASON_MAX];
  CHECK(sc_parse_url("https://nas.lan:5006/dav/scans/", &u, r) == 0);
  CHECK(u.is_tls && strcmp(u.host, "nas.lan") == 0 && u.port == 5006);
  CHECK(strcmp(u.base, "/dav/scans") == 0);
  CHECK(sc_parse_url("http://10.0.0.2", &u, r) == 0);
  CHECK(u.is_tls == false && u.port == 80 && u.base[0] == 0);
  CHECK(sc_parse_url("https://h/", &u, r) == 0);
  CHECK(u.port == 443 && u.base[0] == 0);
  CHECK(sc_parse_url("ftp://x/", &u, r) == -1);
  CHECK(sc_parse_url("https://a b/", &u, r) == -1);
  CHECK(sc_parse_url("https://:80/", &u, r) == -1);
  CHECK(sc_parse_url("https://h:0/", &u, r) == -1);
  CHECK(sc_parse_url("https://h:65536/", &u, r) == -1);
  CHECK(sc_parse_url("https://h:80x/", &u, r) == -1);
  CHECK(sc_parse_url("https://h/a\tb", &u, r) == -1);
  CHECK(sc_parse_url("https://h/caf\xc3\xa9", &u, r) == -1);
}

static void test_basic_auth(void) {
  char header[256];
  /* RFC 7617's example */
  sc_basic_authorization("Aladdin", "open sesame", header, sizeof header);
  CHECK(strcmp(header, "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==") == 0);
  /* the padding: "a:b" (none), "a:" (two), "ab:" (one) */
  sc_basic_authorization("a", "b", header, sizeof header);
  CHECK(strcmp(header, "Basic YTpi") == 0);
  sc_basic_authorization("a", "", header, sizeof header);
  CHECK(strcmp(header, "Basic YTo=") == 0);
  sc_basic_authorization("ab", "", header, sizeof header);
  CHECK(strcmp(header, "Basic YWI6") == 0);
}

/* a canned byte stream behind sc_net_ops: receive hands out at most
 * step bytes, then 0 (closed) */
typedef struct canned {
  const char* bytes;
  size_t length, at, step;
} canned;

static int32_t canned_receive(void* c, uint8_t* bytes, size_t capacity,
                              uint32_t t) {
  canned* k = c;
  (void)t;
  size_t n = k->length - k->at;
  if(n > k->step) n = k->step;
  if(n > capacity) n = capacity;
  memcpy(bytes, k->bytes + k->at, n);
  k->at += n;
  return (int32_t)n;
}

/* reads one response from text, step bytes per receive */
static int32_t read_canned(const char* text, size_t step, bool is_head,
                           sc_http_response* response, char* body,
                           size_t capacity, canned* k) {
  static sc_upload u;
  static sc_net_ops ops;
  memset(&ops, 0, sizeof ops);
  ops.context = k;
  ops.receive = canned_receive;
  memset(&u, 0, sizeof u);
  u.config.net = &ops;
  u.config.io_timeout_ms = 1000;
  k->bytes = text;
  k->length = strlen(text);
  k->at = 0;
  k->step = step;
  return sc_http_read_response(&u, is_head, response, body, capacity);
}

static void test_response(void) {
  sc_http_response h;
  char body[16];
  canned k;
  for(size_t step = 1; step <= 4096; step *= 8) {
    /* Content-Length, headers in any case */
    const char* length =
      "HTTP/1.1 201 Created\r\ncontent-LENGTH: 5\r\nX-A: b\r\n\r\nhelloHTTP";
    CHECK(read_canned(length, step, false, &h, body, sizeof body, &k) == 0);
    CHECK(h.status == 201 && h.content_length == 5 && h.is_chunked == false);
    CHECK(h.is_close == false && strcmp(body, "hello") == 0);
    /* byte by byte, the body read stops at its end */
    if(step == 1) CHECK(k.at == k.length - 4);
    /* chunked with an extension and a trailer; Connection: close */
    const char* chunked =
      "HTTP/1.1 404 Not Found\r\nTransfer-Encoding: "
      "Chunked\r\nConnection: Close\r\n\r\n"
      "4;x=y\r\nabcd\r\nA\r\n0123456789\r\n0\r\n"
      "T: 1\r\n\r\n";
    CHECK(read_canned(chunked, step, false, &h, body, 12, &k) == 0);
    CHECK(h.status == 404 && h.is_chunked && h.is_close);
    CHECK(h.content_length == -1 && k.at == k.length);
    /* the body kept is cut at capacity - 1 */
    CHECK(strcmp(body, "abcd0123456") == 0);
    /* to the close, after a 100 Continue */
    const char* closed =
      "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.0 200 OK\r\n\r\nall of it";
    CHECK(read_canned(closed, step, false, &h, NULL, 0, &k) == 0);
    CHECK(h.status == 200 && h.is_close && h.content_length == -1);
    CHECK(k.at == k.length);
    /* HEAD: a length but no body; 204: none either */
    const char* head = "HTTP/1.1 200 OK\r\nContent-Length: 99\r\n\r\n";
    CHECK(read_canned(head, step, true, &h, body, sizeof body, &k) == 0);
    CHECK(h.status == 200 && h.content_length == 99 && body[0] == 0);
    const char* none = "HTTP/1.1 204 No Content\r\n\r\n";
    CHECK(read_canned(none, step, false, &h, body, sizeof body, &k) == 0);
    CHECK(h.status == 204 && body[0] == 0);
  }
  /* refused: not HTTP, a bad status, a body cut short, a bad chunk, a
   * head that never ends */
  const char* bad[] = {
    "SMTP 220 hi\r\n\r\n",
    "HTTP/1.1 2x0 OK\r\n\r\n",
    "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nshort",
    "HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n",
    "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n",
    "HTTP/1.1 200 OK\r\nX: never ends",
  };
  for(size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    CHECK(read_canned(bad[i], 7, false, &h, body, sizeof body, &k) == -1);
  }
}

/* the fake server's answers through the reader: MKCOL, then again */
static void test_fake_exchange(void) {
  static fake_dav d;
  static sc_upload u;
  memset(&d, 0, sizeof d);
  sc_net_ops ops = dav_ops(&d);
  memset(&u, 0, sizeof u);
  u.config.net = &ops;
  u.config.io_timeout_ms = 1000;
  char r[SC_REASON_MAX];
  sc_http_response h;
  const char* mkcol = "MKCOL /dav/a HTTP/1.1\r\nHost: x\r\n\r\n";
  CHECK(ops.connect(ops.context, "x", 80, false, true, 1000, r) == 0);
  CHECK(ops.send(ops.context, (const uint8_t*)mkcol, strlen(mkcol), 1000) == 0);
  CHECK(sc_http_read_response(&u, false, &h, NULL, 0) == 0);
  CHECK(h.status == 201 && h.content_length == 0);
  CHECK(ops.send(ops.context, (const uint8_t*)mkcol, strlen(mkcol), 1000) == 0);
  CHECK(sc_http_read_response(&u, false, &h, NULL, 0) == 0);
  CHECK(h.status == 405 && d.requests == 2);
  /* nothing more to read: an error, not a hang */
  CHECK(sc_http_read_response(&u, false, &h, NULL, 0) == -1);
}

/* a source of n bytes: byte k of the file is (k * 7 + 3) & 0xff */
typedef struct pattern {
  uint64_t base;
} pattern;

static void pattern_source(void* c, uint64_t offset, uint8_t* b, size_t n) {
  const pattern* p = c;
  for(size_t i = 0; i < n; i++) {
    b[i] = (uint8_t)(((p->base + offset + i) * 7 + 3) & 0xff);
  }
}

static char g_reports[1024];
static void report(void* c, const char* line) {
  (void)c;
  strncat(g_reports, line, sizeof g_reports - strlen(g_reports) - 2);
  strcat(g_reports, "\n");
}

/* the last upload's final path (sc_upload's path) and the upload */
static char g_final_path[512];
static sc_upload g_last;

/* a 1000 B header then rows of 600 B up to total: the archive's shape;
 * user/password: NULL for none */
static sc_upload_result upload_as(fake_dav* d, sc_resume_dialect dialect,
                                  uint64_t total, const char* user,
                                  const char* password,
                                  char reason[SC_REASON_MAX]) {
  sc_upload* const up = &g_last;
  sc_target t;
  memset(&t, 0, sizeof t);
  snprintf(t.url, sizeof t.url, "http://127.0.0.1:8081/dav");
  if(user != NULL) snprintf(t.user, sizeof t.user, "%s", user);
  if(password != NULL) snprintf(t.password, sizeof t.password, "%s", password);
  t.resume = dialect;
  sc_net_ops net = dav_ops(d);
  volatile int abort_flag = 0;
  sc_upload_config c = {&t,    &net,  &abort_flag, 60000, 10000, report,
                        NULL,  false, NULL,        NULL,  0};
  g_reports[0] = 0;
  g_final_path[0] = 0;
  sc_upload_result r = sc_upload_begin(up, &c, "s1/03.dng", total, reason);
  for(uint64_t at = 0; r == SC_UPLOAD_OK && at < total;) {
    uint64_t n = at == 0 ? 1000 : 600;
    if(at + n > total) n = total - at;
    pattern p = {at};
    r = sc_upload_segment(up, n, pattern_source, &p, reason);
    at += n;
  }
  if(r == SC_UPLOAD_OK) r = sc_upload_end(up, reason);
  if(r == SC_UPLOAD_OK) {
    snprintf(g_final_path, sizeof g_final_path, "%s", up->path);
  }
  if(r != SC_UPLOAD_OK) sc_upload_cancel(up);
  return r;
}

static sc_upload_result upload(fake_dav* d, sc_resume_dialect dialect,
                               uint64_t total, char reason[SC_REASON_MAX]) {
  return upload_as(d, dialect, total, NULL, NULL, reason);
}

static bool file_is_pattern(fake_dav* d, const char* path, uint32_t total) {
  dav_file* f = dav_find(d, path);
  if(f == NULL || f->length != total) return false;
  for(uint32_t k = 0; k < total; k++) {
    if(f->bytes[k] != (uint8_t)((k * 7 + 3) & 0xff)) return false;
  }
  return true;
}

static void test_upload(void) {
  char r[SC_REASON_MAX];
  static fake_dav d;
  sc_resume_dialect dialects[] = {SC_RESUME_CONTENT_RANGE, SC_RESUME_NONE};
  for(int i = 0; i < 2; i++) {
    /* whole, with the folder made */
    memset(&d, 0, sizeof d);
    d.dialect = dialects[i];
    CHECK(upload(&d, dialects[i], 7000, r) == SC_UPLOAD_OK);
    CHECK(file_is_pattern(&d, "/dav/s1/03.dng", 7000));
    CHECK(dav_find(&d, "/dav/s1") != NULL &&
          dav_find(&d, "/dav/s1")->is_folder);
    CHECK(strcmp(g_final_path, "s1/03.dng") == 0);
    /* the same again: under _2, then _3; the first never touched */
    dav_find(&d, "/dav/s1/03.dng")->bytes[0] ^= 0xff;
    CHECK(upload(&d, dialects[i], 7000, r) == SC_UPLOAD_OK);
    CHECK(strcmp(g_final_path, "s1/03_2.dng") == 0);
    CHECK(file_is_pattern(&d, "/dav/s1/03_2.dng", 7000));
    CHECK(upload(&d, dialects[i], 7000, r) == SC_UPLOAD_OK);
    CHECK(strcmp(g_final_path, "s1/03_3.dng") == 0);
    CHECK(file_is_pattern(&d, "/dav/s1/03_3.dng", 7000));
    dav_find(&d, "/dav/s1/03.dng")->bytes[0] ^= 0xff;
    CHECK(file_is_pattern(&d, "/dav/s1/03.dng", 7000));
    dav_free(&d);
  }
  /* a drop mid-row: resumed by a Content-Range PUT, byte-identical */
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.drop_at = 3100;
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_OK);
  CHECK(file_is_pattern(&d, "/dav/s1/03.dng", 7000));
  CHECK(strstr(g_reports, "reconnecting to target (1s)") != NULL);
  dav_free(&d);
  /* no dialect: a drop fails at once, and the partial file is deleted */
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_NONE;
  d.drop_at = 3100;
  CHECK(upload(&d, SC_RESUME_NONE, 7000, r) == SC_UPLOAD_FAILED);
  CHECK(strstr(r, "no resume (server lacks partial PUT)") != NULL);
  CHECK(dav_find(&d, "/dav/s1/03.dng") == NULL);
  dav_free(&d);
  /* the server away for 70 s after a drop: gives up after 60 s */
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.drop_at = 3100;
  d.away_ms = 70000;
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_FAILED);
  CHECK(strncmp(r, "target: gave up after 60 s at ", 30) == 0);
  dav_free(&d);
  /* away 20 s: resumes, the backoff 1, 2, 4, 8, 15 s */
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.drop_at = 3100;
  d.away_ms = 20000;
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_OK);
  CHECK(file_is_pattern(&d, "/dav/s1/03.dng", 7000));
  CHECK(strstr(g_reports,
               "(1s)\nreconnecting to target (2s)\n"
               "reconnecting to target (4s)\n"
               "reconnecting to target (8s)\n"
               "reconnecting to target (15s)\n") != NULL);
  CHECK(d.now_ms == 30000);
  dav_free(&d);
  /* 507 and 401: fatal */
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.force_status = 507;
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_FATAL);
  CHECK(strcmp(r, "target: 507 insufficient storage") == 0);
  CHECK(dav_find(&d, "/dav/s1/03.dng") == NULL);
  dav_free(&d);
  memset(&d, 0, sizeof d);
  d.authorization = "Basic eDp5";
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_FATAL);
  CHECK(strcmp(r, "target: 401 unauthorized") == 0);
  dav_free(&d);
}

static void test_probe(void) {
  static fake_dav d;
  /* the probe tries Content-Range, else TUS (OPTIONS), else none */
  sc_resume_dialect want[] = {SC_RESUME_CONTENT_RANGE, SC_RESUME_NONE,
                              SC_RESUME_TUS};
  for(int i = 0; i < 3; i++) {
    memset(&d, 0, sizeof d);
    d.dialect = want[i];
    sc_target t;
    memset(&t, 0, sizeof t);
    snprintf(t.url, sizeof t.url, "http://127.0.0.1:8081/dav");
    sc_net_ops net = dav_ops(&d);
    sc_resume_dialect got = SC_RESUME_UNTESTED;
    char r[SC_REASON_MAX];
    CHECK(sc_webdav_probe(&t, &net, &got, r) == SC_UPLOAD_OK);
    CHECK(got == want[i]);
    CHECK(dav_find(&d, "/dav/.sancho-probe") == NULL);
    dav_free(&d);
  }
  memset(&d, 0, sizeof d);
  d.authorization = "Basic eDp5";
  sc_target t;
  memset(&t, 0, sizeof t);
  snprintf(t.url, sizeof t.url, "http://127.0.0.1:8081/dav");
  sc_net_ops net = dav_ops(&d);
  sc_resume_dialect got;
  char r[SC_REASON_MAX];
  CHECK(sc_webdav_probe(&t, &net, &got, r) == SC_UPLOAD_FATAL);
  CHECK(strcmp(r, "target: 401 unauthorized") == 0);
  /* the right password: through */
  snprintf(t.user, sizeof t.user, "x");
  snprintf(t.password, sizeof t.password, "y");
  CHECK(sc_webdav_probe(&t, &net, &got, r) == SC_UPLOAD_OK);
  CHECK(got == SC_RESUME_NONE);
  CHECK(dav_find(&d, "/dav/.sancho-probe") == NULL);
  /* a server that answers 500 to the first PUT: failed */
  d.force_status = 500;
  CHECK(sc_webdav_probe(&t, &net, &got, r) == SC_UPLOAD_FAILED);
  CHECK(strcmp(r, "target: PUT 500") == 0);
  dav_free(&d);
}

static void from_bytes(void* context, uint64_t offset, uint8_t* buffer,
                       size_t length) {
  memcpy(buffer, (const uint8_t*)context + offset, length);
}

/* resume=tus through sc_webdav itself: the origin rule, the creation
 * (a Location path resolved on the connection's origin), PATCH
 * segments, a drop resumed by the upload URL's offset */
static void test_tus(void) {
  CHECK(sc_webdav_same_origin("https://Cloud.lan/dav", "https://cloud.LAN/x"));
  CHECK(sc_webdav_same_origin("https://h/dav", "https://h:443/data/t?x=1"));
  CHECK(sc_webdav_same_origin("http://h:8080/dav", "http://h:8080"));
  CHECK(sc_webdav_same_origin("https://h/dav", "http://h/data/t") == false);
  CHECK(sc_webdav_same_origin("https://h/dav", "https://h:8443/d") == false);
  CHECK(sc_webdav_same_origin("https://h/dav", "https://h.evil/d") == false);
  CHECK(sc_webdav_same_origin("https://h/dav", "/data/t") == false);
  CHECK(sc_webdav_same_origin("https://h/dav", "https://h/a b") == false);
  static fake_dav d;
  static uint8_t bytes[20000];
  for(uint32_t i = 0; i < sizeof bytes; i++) bytes[i] = (uint8_t)(i * 13);
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_TUS;
  sc_target t;
  memset(&t, 0, sizeof t);
  snprintf(t.url, sizeof t.url, "http://127.0.0.1:8081/dav");
  t.resume = SC_RESUME_TUS;
  sc_net_ops net = dav_ops(&d);
  sc_upload_config c;
  memset(&c, 0, sizeof c);
  c.target = &t;
  c.net = &net;
  static sc_upload u;
  char r[SC_REASON_MAX];
  CHECK(sc_upload_tus_begin(&u, &c, "a.jpg", sizeof bytes, r) == SC_UPLOAD_OK);
  CHECK(strcmp(u.location, "http://127.0.0.1:8081/data/1") == 0);
  CHECK(strcmp(d.uploads[0].name, "/dav/a.jpg") == 0);
  CHECK(sc_upload_segment(&u, 8000, from_bytes, bytes, r) == SC_UPLOAD_OK);
  sc_upload_release(&u);
  /* the next PATCH drops 500 B in */
  d.drop_at = 8500;
  char url[SC_UPLOAD_URL_MAX];
  snprintf(url, sizeof url, "http://127.0.0.1:8081/data/1");
  c.landed_length = 8000;
  CHECK(sc_upload_tus_resume(&u, &c, url, 0, 8000, r) == SC_UPLOAD_OK);
  CHECK(u.total == sizeof bytes);
  CHECK(sc_upload_segment(&u, 8000, from_bytes, bytes + 8000, r) ==
        SC_UPLOAD_FAILED);
  sc_upload_release(&u);
  CHECK(sc_upload_tus_resume(&u, &c, url, 0, 8000, r) == SC_UPLOAD_OK);
  CHECK(u.acknowledged == 8500 && u.skip == 500);
  CHECK(sc_upload_segment(&u, 8000, from_bytes, bytes + 8000, r) ==
        SC_UPLOAD_OK);
  sc_upload_release(&u);
  c.landed_length = 4000;
  CHECK(sc_upload_tus_resume(&u, &c, url, 0, 16000, r) == SC_UPLOAD_OK);
  CHECK(sc_upload_segment(&u, 4000, from_bytes, bytes + 16000, r) ==
        SC_UPLOAD_OK);
  CHECK(sc_upload_end(&u, r) == SC_UPLOAD_OK);
  dav_file* f = dav_find(&d, "/dav/a.jpg");
  CHECK(f != NULL && f->length == sizeof bytes);
  CHECK(f != NULL && memcmp(f->bytes, bytes, sizeof bytes) == 0);
  /* another origin's upload URL: refused, nothing sent */
  uint32_t requests = d.requests;
  CHECK(sc_upload_tus_resume(&u, &c, "http://127.0.0.1:8082/data/1", 0, 8000,
                             r) == SC_UPLOAD_FAILED);
  CHECK(d.requests == requests);
  /* no size: no creation (no defer-length) */
  CHECK(sc_upload_tus_begin(&u, &c, "b.jpg", 0, r) == SC_UPLOAD_FAILED);
  dav_free(&d);
}

/* Connection: close on every answer: each request on a new connection
 * (resume=none's one PUT too) */
static void test_connection_close(void) {
  char r[SC_REASON_MAX];
  static fake_dav d;
  sc_resume_dialect dialects[] = {SC_RESUME_NONE, SC_RESUME_CONTENT_RANGE};
  for(int i = 0; i < 2; i++) {
    memset(&d, 0, sizeof d);
    d.dialect = dialects[i];
    d.is_close = true;
    CHECK(upload(&d, dialects[i], 7000, r) == SC_UPLOAD_OK);
    CHECK(file_is_pattern(&d, "/dav/s1/03.dng", 7000));
    CHECK(d.connects > 2);
    dav_free(&d);
  }
}

/* 507 (or 401) answered before the body is read: fatal, not a lost
 * connection, in both forms */
static void test_early_answer(void) {
  char r[SC_REASON_MAX];
  static fake_dav d;
  sc_resume_dialect dialects[] = {SC_RESUME_NONE, SC_RESUME_CONTENT_RANGE};
  int32_t statuses[] = {507, 401};
  const char* reasons[] = {"target: 507 insufficient storage",
                           "target: 401 unauthorized"};
  for(int i = 0; i < 2; i++) {
    for(int k = 0; k < 2; k++) {
      memset(&d, 0, sizeof d);
      d.dialect = dialects[i];
      d.early_status = statuses[k];
      CHECK(upload(&d, dialects[i], 70000, r) == SC_UPLOAD_FATAL);
      CHECK(strcmp(r, reasons[k]) == 0);
      CHECK(dav_find(&d, "/dav/s1/03.dng") == NULL);
      dav_free(&d);
    }
  }
}

/* the file appears between the HEAD and the PUT: If-None-Match: * keeps
 * it; segments take the next name, the one PUT fails */
static void test_appears_meanwhile(void) {
  char r[SC_REASON_MAX];
  static fake_dav d;
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.appear = "/dav/s1/03.dng";
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_OK);
  CHECK(file_is_pattern(&d, "/dav/s1/03_2.dng", 7000));
  CHECK(dav_find(&d, "/dav/s1/03.dng")->length == 0);
  dav_free(&d);
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_NONE;
  d.appear = "/dav/s1/03.dng";
  CHECK(upload(&d, SC_RESUME_NONE, 7000, r) == SC_UPLOAD_FAILED);
  CHECK(strcmp(r, "target: s1/03.dng appeared during the upload") == 0);
  CHECK(dav_find(&d, "/dav/s1/03.dng") != NULL);
  dav_free(&d);
}

/* the start (connect, HEAD, MKCOL) retried within the budget; a refusal
 * for good (TLS, LAN) fatal at once */
static void test_begin_retries(void) {
  char r[SC_REASON_MAX];
  static fake_dav d;
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.away_until_ms = 5000;
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_OK);
  CHECK(file_is_pattern(&d, "/dav/s1/03.dng", 7000));
  CHECK(strstr(g_reports,
               "reconnecting to target (1s)\n"
               "reconnecting to target (2s)\n"
               "reconnecting to target (4s)\n") != NULL);
  dav_free(&d);
  memset(&d, 0, sizeof d);
  d.away_until_ms = 70000;
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_FAILED);
  CHECK(strcmp(r, "target: gave up after 60 s at 0 B") == 0);
  dav_free(&d);
  memset(&d, 0, sizeof d);
  d.refuse_for_good = "plain http for a LAN address only";
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_FATAL);
  CHECK(strcmp(r, "target: plain http for a LAN address only") == 0);
  CHECK(d.connects == 1);
  dav_free(&d);
}

static bool is_zero(const void* bytes, size_t length) {
  const uint8_t* b = bytes;
  for(size_t i = 0; i < length; i++) {
    if(b[i] != 0) return false;
  }
  return true;
}

/* the credentials do not stay in the upload after its end or cancel */
static void test_wiped(void) {
  char r[SC_REASON_MAX];
  static fake_dav d;
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.authorization = "Basic eDp5";
  CHECK(upload_as(&d, SC_RESUME_CONTENT_RANGE, 7000, "x", "y", r) ==
        SC_UPLOAD_OK);
  CHECK(is_zero(g_last.authorization, sizeof g_last.authorization));
  CHECK(is_zero(g_last.buffer, sizeof g_last.buffer));
  dav_free(&d);
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_NONE;
  d.authorization = "Basic eDp5";
  d.drop_at = 3100;
  CHECK(upload_as(&d, SC_RESUME_NONE, 7000, "x", "y", r) == SC_UPLOAD_FAILED);
  CHECK(dav_find(&d, "/dav/s1/03.dng") == NULL);
  CHECK(is_zero(g_last.authorization, sizeof g_last.authorization));
  CHECK(is_zero(g_last.buffer, sizeof g_last.buffer));
  dav_free(&d);
}

/* the probe leaves a .sancho-probe it did not make alone */
static void test_probe_keeps_a_file(void) {
  static fake_dav d;
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  dav_file* f = dav_make(&d, "/dav/.sancho-probe");
  memcpy(f->bytes, "mine", 4);
  f->length = 4;
  sc_target t;
  memset(&t, 0, sizeof t);
  snprintf(t.url, sizeof t.url, "http://127.0.0.1:8081/dav");
  sc_net_ops net = dav_ops(&d);
  sc_resume_dialect got = SC_RESUME_UNTESTED;
  char r[SC_REASON_MAX];
  CHECK(sc_webdav_probe(&t, &net, &got, r) == SC_UPLOAD_FAILED);
  CHECK(strcmp(r, "target: .sancho-probe exists (remove it)") == 0);
  f = dav_find(&d, "/dav/.sancho-probe");
  CHECK(f != NULL && f->length == 4 && memcmp(f->bytes, "mine", 4) == 0);
  dav_free(&d);
}

/* a drop inside the first segment: the partial file is ours, the
 * retried PUT goes over it (no If-None-Match), same name */
static void test_drop_in_first_segment(void) {
  char r[SC_REASON_MAX];
  static fake_dav d;
  memset(&d, 0, sizeof d);
  d.dialect = SC_RESUME_CONTENT_RANGE;
  d.drop_at = 500;
  CHECK(upload(&d, SC_RESUME_CONTENT_RANGE, 7000, r) == SC_UPLOAD_OK);
  CHECK(strcmp(g_final_path, "s1/03.dng") == 0);
  CHECK(file_is_pattern(&d, "/dav/s1/03.dng", 7000));
  CHECK(dav_find(&d, "/dav/s1/03_2.dng") == NULL);
  dav_free(&d);
}

/* the suffix rule: before the extension, at the end without one */
static void test_suffixed_name(void) {
  char out[32];
  CHECK(sc_suffixed_name("s1/03.dng", 1, out, sizeof out) == 0);
  CHECK(strcmp(out, "s1/03.dng") == 0);
  CHECK(sc_suffixed_name("s1/03.dng", 2, out, sizeof out) == 0);
  CHECK(strcmp(out, "s1/03_2.dng") == 0);
  CHECK(sc_suffixed_name("a.b/03", 12, out, sizeof out) == 0);
  CHECK(strcmp(out, "a.b/03_12") == 0);
  CHECK(sc_suffixed_name("s1/.probe", 3, out, sizeof out) == 0);
  CHECK(strcmp(out, "s1/.probe_3") == 0);
  CHECK(sc_suffixed_name("s1/03.dng", 2, out, 11) == -1);
}

int main(void) {
  test_url();
  test_basic_auth();
  test_response();
  test_fake_exchange();
  test_upload();
  test_probe();
  test_tus();
  test_connection_close();
  test_early_answer();
  test_appears_meanwhile();
  test_begin_retries();
  test_wiped();
  test_probe_keeps_a_file();
  test_drop_in_first_segment();
  test_suffixed_name();
  return TEST_DONE();
}
