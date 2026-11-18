/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The quick-scan relay (POST /api/connections/{id}/upload, decision 16)
 * over the in-process fake WebDAV server (sancho/test/fake_dav.h): a
 * file in segments with resume=content-range, the free name and the
 * name later segments reuse, the exact name of a .jpg.txt, resume=none
 * as one request, a failed segment retried, the refusals; a later
 * segment never writes into a file of another size, the relay refused
 * while the connection is held, a retry after a lost answer (again=1)
 * taking the lost write as written; a file whose size is known only at
 * its last segment (decision 17); resume=tus (decision 18): the
 * creation, segments by upload URL, a resume after a drop, the free
 * name, the upload URL's origin. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fake_dav.h"
#include "net.h"
#include "target.h"
#include "test/ftest.h"

static char g_dir[] = "/tmp/test_upload_XXXXXX";
static char g_path[64];
static char g_legacy[64];
static fake_dav g_dav;
static sc_net_ops g_ops;

/* 600 KiB: three segments (256, 256, 88 KiB) */
#define FILE_BYTES (600u * 1024u)
#define SEGMENT_BYTES (256u * 1024u)
static char g_file[FILE_BYTES];

static bool is_idle(void) { return false; }

static void write_text(const char* path, const char* text) {
  FILE* f = fopen(path, "wb");
  fputs(text, f);
  fclose(f);
}

static void reset(sc_resume_dialect dialect) {
  dav_free(&g_dav);
  memset(&g_dav, 0, sizeof g_dav);
  g_dav.dialect = dialect;
  g_ops = dav_ops(&g_dav);
}

static target_upload_answer send_segment(const char* id, const char* name,
                                         bool is_exact, uint64_t size,
                                         uint64_t offset, uint64_t length) {
  target_segment q = {id,     name,    is_exact,
                      size,   offset,  g_file + offset,
                      (size_t)length, false, NULL};
  target_upload_answer a;
  target_upload(&q, &g_ops, &a);
  return a;
}

/* a segment of bytes (not g_file's own at offset); again: a retry
 * after a lost answer */
static target_upload_answer send_bytes(const char* name, bool is_exact,
                                       uint64_t size, uint64_t offset,
                                       const char* bytes, uint64_t length,
                                       bool is_again) {
  target_segment q = {"nas",  name,  is_exact,        size,
                      offset, bytes, (size_t)length, is_again, NULL};
  target_upload_answer a;
  target_upload(&q, &g_ops, &a);
  return a;
}

/* the whole file in segments; the first answer's name the later ones' */
static target_upload_answer send_file(const char* id, const char* name,
                                      bool is_exact, uint64_t size) {
  target_upload_answer a;
  char final[TARGET_NAME_MAX];
  snprintf(final, sizeof final, "%s", name);
  for(uint64_t at = 0; at < size; at += SEGMENT_BYTES) {
    uint64_t length = size - at < SEGMENT_BYTES ? size - at : SEGMENT_BYTES;
    a = send_segment(id, final, is_exact, size, at, length);
    if(a.status != 200) return a;
    snprintf(final, sizeof final, "%s", a.name);
  }
  return a;
}

static bool stored_is(const char* path, uint64_t size) {
  dav_file* f = dav_find(&g_dav, path);
  return f != NULL && f->length == size && memcmp(f->bytes, g_file, size) == 0;
}

static void test_content_range(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  target_upload_answer a = send_file("nas", "roll a.jpg", false, FILE_BYTES);
  CHECK(a.status == 200 && a.offset == FILE_BYTES);
  CHECK(strcmp(a.name, "roll a.jpg") == 0);
  /* the name went out encoded; the bytes are the file's */
  CHECK(stored_is("/dav/roll%20a.jpg", FILE_BYTES));
  /* a second file of that name: the free one, which the later segments
   * reuse */
  a = send_file("nas", "roll a.jpg", false, FILE_BYTES);
  CHECK(a.status == 200 && strcmp(a.name, "roll a_2.jpg") == 0);
  CHECK(stored_is("/dav/roll%20a_2.jpg", FILE_BYTES));
  /* the .jpg.txt beside it: exactly that name, or 409 */
  a = send_file("nas", "roll a_2.jpg.txt", true, 100);
  CHECK(a.status == 200 && strcmp(a.name, "roll a_2.jpg.txt") == 0);
  a = send_file("nas", "roll a_2.jpg.txt", true, 100);
  CHECK(a.status == 409 && strstr(a.reason, "exists") != NULL);
}

static void test_retry_a_segment(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  target_upload_answer a =
    send_segment("nas", "f.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == SEGMENT_BYTES);
  /* the second segment fails once: 502, no retry inside, the bytes
   * before it kept */
  g_dav.force_status = 503;
  uint32_t connects = g_dav.connects;
  a = send_segment("nas", "f.jpg", false, FILE_BYTES, SEGMENT_BYTES,
                   SEGMENT_BYTES);
  CHECK(a.status == 502 && a.is_fatal == false);
  CHECK(strcmp(a.reason, "target: 503 on PUT") == 0);
  CHECK(g_dav.connects == connects + 1);
  CHECK(dav_find(&g_dav, "/dav/f.jpg") != NULL);
  /* the page's retry of it, then the last */
  a = send_segment("nas", "f.jpg", false, FILE_BYTES, SEGMENT_BYTES,
                   SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  a = send_segment("nas", "f.jpg", false, FILE_BYTES, 2 * SEGMENT_BYTES,
                   FILE_BYTES - 2 * SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == FILE_BYTES);
  CHECK(stored_is("/dav/f.jpg", FILE_BYTES));
  /* 401: fatal, the page stops */
  g_dav.force_status = 401;
  a = send_segment("nas", "g.jpg", false, 100, 0, 100);
  CHECK(a.status == 502 && a.is_fatal);
}

static void test_a_failed_first_segment(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  /* the first PUT drops halfway: its partial file is ours, deleted */
  g_dav.drop_at = 1000;
  target_upload_answer a =
    send_segment("nas", "h.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES);
  CHECK(a.status == 502 && a.is_fatal == false);
  CHECK(dav_find(&g_dav, "/dav/h.jpg") == NULL);
  /* the retry gets the same name */
  a = send_file("nas", "h.jpg", false, FILE_BYTES);
  CHECK(a.status == 200 && strcmp(a.name, "h.jpg") == 0);
}

static void test_resume_none(void) {
  reset(SC_RESUME_NONE);
  target_upload_answer a = send_segment("one", "s.jpg", false, 5000, 0, 5000);
  CHECK(a.status == 200 && strcmp(a.name, "s.jpg") == 0);
  CHECK(stored_is("/s.jpg", 5000));
  /* more than one request holds: refused before any byte goes */
  uint32_t requests = g_dav.requests;
  a = send_segment("one", "b.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES);
  CHECK(a.status == 413 && strstr(a.reason, "lacks partial PUT") != NULL);
  a = send_segment("one", "b.jpg", false, 5000, 0, 4000);
  CHECK(a.status == 422);
  CHECK(g_dav.requests == requests);
}

static void test_refusals(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  target_upload_answer a = send_segment("nope", "a.jpg", false, 10, 0, 10);
  CHECK(a.status == 404);
  a = send_segment("new", "a.jpg", false, 10, 0, 10);
  CHECK(a.status == 422 && strstr(a.reason, "not tested") != NULL);
  a = send_segment("nas", "a/b.jpg", false, 10, 0, 10);
  CHECK(a.status == 422);
  a = send_segment("nas", ".hidden", false, 10, 0, 10);
  CHECK(a.status == 422);
  /* past the end, empty, more than a segment */
  a = send_segment("nas", "a.jpg", false, 10, 5, 6);
  CHECK(a.status == 422);
  a = send_segment("nas", "a.jpg", false, 10, 0, 0);
  CHECK(a.status == 422);
  a = send_segment("nas", "a.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES + 1);
  CHECK(a.status == 422);
  CHECK(g_dav.requests == 0);
}

static void test_resume_checks(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  target_upload_answer a = send_file("nas", "keep.jpg", false, 100);
  CHECK(a.status == 200);
  /* a later segment naming a file of another size: 409, untouched */
  a = send_bytes("keep.jpg", false, 2, 1, "x", 1, false);
  CHECK(a.status == 409 && strstr(a.reason, "holds 100 B") != NULL);
  CHECK(stored_is("/dav/keep.jpg", 100));
  /* again does not help: the bytes there are not this segment's */
  a = send_bytes("keep.jpg", false, 200, 99, "x", 1, true);
  CHECK(a.status == 409 && stored_is("/dav/keep.jpg", 100));
  /* a file that is not there */
  a = send_bytes("gone.jpg", false, 2, 1, "x", 1, false);
  CHECK(a.status == 409 && strstr(a.reason, "not there") != NULL);
  CHECK(dav_find(&g_dav, "/dav/gone.jpg") == NULL);
  /* a later segment's answer lost: the retry finds it all there (HEAD,
   * GET; nothing sent again); other bytes there: 409 */
  a = send_segment("nas", "r.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES);
  CHECK(a.status == 200);
  a = send_segment("nas", "r.jpg", false, FILE_BYTES, SEGMENT_BYTES,
                   SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  a = send_bytes("r.jpg", false, FILE_BYTES, SEGMENT_BYTES, g_file,
                 SEGMENT_BYTES, false);
  CHECK(a.status == 409 && stored_is("/dav/r.jpg", 2 * SEGMENT_BYTES));
  uint32_t requests = g_dav.requests;
  a = send_segment("nas", "r.jpg", false, FILE_BYTES, SEGMENT_BYTES,
                   SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  CHECK(g_dav.requests == requests + 2);
  a = send_segment("nas", "r.jpg", false, FILE_BYTES, 2 * SEGMENT_BYTES,
                   FILE_BYTES - 2 * SEGMENT_BYTES);
  CHECK(a.status == 200 && stored_is("/dav/r.jpg", FILE_BYTES));
  /* a later segment cut halfway: its retry writes on over its own
   * first bytes */
  a = send_segment("nas", "c.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES);
  CHECK(a.status == 200);
  g_dav.drop_at = SEGMENT_BYTES + 1000;
  a = send_segment("nas", "c.jpg", false, FILE_BYTES, SEGMENT_BYTES,
                   SEGMENT_BYTES);
  CHECK(a.status == 502);
  CHECK(dav_find(&g_dav, "/dav/c.jpg")->length == SEGMENT_BYTES + 1000);
  a = send_segment("nas", "c.jpg", false, FILE_BYTES, SEGMENT_BYTES,
                   SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  CHECK(stored_is("/dav/c.jpg", 2 * SEGMENT_BYTES));
}

static void test_busy(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  /* the archive's upload holds the one connection: 409 at once */
  CHECK(net_try_hold() == 0);
  target_segment q = {"nas", "b.jpg", false, 10, 0, g_file, 10, false, NULL};
  target_upload_answer a;
  target_upload_relay(&q, &a);
  CHECK(a.status == 409 && strcmp(a.reason, "busy") == 0);
  CHECK(a.is_fatal == false);
  net_release();
  /* released: the hold is free again */
  CHECK(net_try_hold() == 0);
  net_release();
}

static void test_lost_first_answer(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  /* one segment written, its answer lost: the retry finds it, no _2 */
  target_upload_answer a = send_segment("nas", "l.jpg", false, 5000, 0, 5000);
  CHECK(a.status == 200);
  a = send_bytes("l.jpg", false, 5000, 0, g_file, 5000, true);
  CHECK(a.status == 200 && strcmp(a.name, "l.jpg") == 0 && a.offset == 5000);
  CHECK(dav_find(&g_dav, "/dav/l_2.jpg") == NULL);
  /* the exact .jpg.txt: written, not 409 */
  a = send_segment("nas", "l.jpg.txt", true, 100, 0, 100);
  CHECK(a.status == 200);
  a = send_bytes("l.jpg.txt", true, 100, 0, g_file, 100, true);
  CHECK(a.status == 200 && strcmp(a.name, "l.jpg.txt") == 0);
  /* another file's bytes there: 409, never overwritten */
  a = send_bytes("l.jpg.txt", true, 100, 0, g_file + 1, 100, true);
  CHECK(a.status == 409 && stored_is("/dav/l.jpg.txt", 100));
  /* not exact: the next free name */
  a = send_bytes("l.jpg", false, 5000, 0, g_file + 1, 5000, true);
  CHECK(a.status == 200 && strcmp(a.name, "l_2.jpg") == 0);
  CHECK(stored_is("/dav/l.jpg", 5000));
  /* the first of three segments: the retry goes on at its end */
  a = send_segment("nas", "m.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES);
  CHECK(a.status == 200);
  a = send_bytes("m.jpg", false, FILE_BYTES, 0, g_file, SEGMENT_BYTES, true);
  CHECK(a.status == 200 && strcmp(a.name, "m.jpg") == 0);
  CHECK(a.offset == SEGMENT_BYTES);
  for(uint64_t at = SEGMENT_BYTES; at < FILE_BYTES; at += SEGMENT_BYTES) {
    uint64_t left = FILE_BYTES - at;
    a = send_segment("nas", "m.jpg", false, FILE_BYTES, at,
                     left < SEGMENT_BYTES ? left : SEGMENT_BYTES);
    CHECK(a.status == 200);
  }
  CHECK(stored_is("/dav/m.jpg", FILE_BYTES));
  CHECK(dav_find(&g_dav, "/dav/m_2.jpg") == NULL);
  /* resume=none: the one request, found as written too */
  reset(SC_RESUME_NONE);
  a = send_segment("one", "s.jpg", false, 5000, 0, 5000);
  CHECK(a.status == 200);
  target_segment q = {"one",  "s.jpg", false, 5000, 0,
                      g_file, 5000,    true,  NULL};
  target_upload(&q, &g_ops, &a);
  CHECK(a.status == 200 && strcmp(a.name, "s.jpg") == 0);
  CHECK(dav_find(&g_dav, "/s_2.jpg") == NULL);
}

/* the JPEG encoded while the scan runs (decision 17): size= only on the
 * last segment; resume=none refuses a segment without it */
static void test_size_at_the_end(void) {
  reset(SC_RESUME_CONTENT_RANGE);
  target_upload_answer a =
    send_segment("nas", "u.jpg", false, 0, 0, SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == SEGMENT_BYTES);
  CHECK(strcmp(a.name, "u.jpg") == 0);
  a = send_segment("nas", "u.jpg", false, 0, SEGMENT_BYTES, SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  a = send_segment("nas", "u.jpg", false, FILE_BYTES, 2 * SEGMENT_BYTES,
                   FILE_BYTES - 2 * SEGMENT_BYTES);
  CHECK(a.status == 200 && a.offset == FILE_BYTES);
  CHECK(stored_is("/dav/u.jpg", FILE_BYTES));
  /* a second one of that name: _2, reused by the unsized segments */
  a = send_segment("nas", "u.jpg", false, 0, 0, SEGMENT_BYTES);
  CHECK(a.status == 200 && strcmp(a.name, "u_2.jpg") == 0);
  a = send_segment("nas", "u_2.jpg", false, SEGMENT_BYTES + 10, SEGMENT_BYTES,
                   10);
  CHECK(a.status == 200 && stored_is("/dav/u_2.jpg", SEGMENT_BYTES + 10));
  a = send_segment("nas", "v.jpg", false, 0, 0, SEGMENT_BYTES + 1);
  CHECK(a.status == 422);
  reset(SC_RESUME_NONE);
  a = send_segment("one", "w.jpg", false, 0, 0, 100);
  CHECK(a.status == 422 && strstr(a.reason, "size=") != NULL);
}

/* one tus segment of g_file: offset, length; upload the URL ("": the
 * first) */
static target_upload_answer send_tus(const char* name, bool is_exact,
                                     uint64_t size, uint64_t offset,
                                     uint64_t length, const char* upload) {
  target_segment q = {"tus",          name,  is_exact, size,  offset,
                      g_file + offset, (size_t)length, false, upload};
  target_upload_answer a;
  target_upload(&q, &g_ops, &a);
  return a;
}

/* the whole file by tus; the first answer's upload URL the later ones' */
static target_upload_answer send_tus_file(const char* name, bool is_exact,
                                          uint64_t size, char* upload) {
  target_upload_answer a;
  char final[TARGET_NAME_MAX];
  snprintf(final, sizeof final, "%s", name);
  upload[0] = 0;
  for(uint64_t at = 0; at < size; at += SEGMENT_BYTES) {
    uint64_t length = size - at < SEGMENT_BYTES ? size - at : SEGMENT_BYTES;
    a = send_tus(final, is_exact, size, at, length, upload);
    if(a.status != 200) return a;
    snprintf(final, sizeof final, "%s", a.name);
    snprintf(upload, SC_UPLOAD_URL_MAX, "%s", a.upload);
  }
  return a;
}

static void reset_tus(void) {
  reset(SC_RESUME_TUS);
  g_dav.tus_origin = "http://10.0.0.2";
}

static void test_tus(void) {
  reset_tus();
  char upload[SC_UPLOAD_URL_MAX];
  /* the first segment creates the upload (its size up front); its URL
   * outside the WebDAV path; the file appears whole at the end */
  target_upload_answer a =
    send_tus("roll t.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES, "");
  CHECK(a.status == 200 && a.offset == SEGMENT_BYTES);
  CHECK(strcmp(a.name, "roll t.jpg") == 0);
  CHECK(strcmp(a.upload, "http://10.0.0.2/data/1") == 0);
  CHECK(dav_find(&g_dav, "/dav/roll%20t.jpg") == NULL);
  snprintf(upload, sizeof upload, "%s", a.upload);
  a = send_tus("roll t.jpg", false, FILE_BYTES, SEGMENT_BYTES, SEGMENT_BYTES,
               upload);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  CHECK(strcmp(a.name, "roll t.jpg") == 0);
  /* the last one without size=: the upload's length from its HEAD */
  a = send_tus("roll t.jpg", false, 0, 2 * SEGMENT_BYTES,
               FILE_BYTES - 2 * SEGMENT_BYTES, upload);
  CHECK(a.status == 200 && a.offset == FILE_BYTES);
  CHECK(stored_is("/dav/roll%20t.jpg", FILE_BYTES));
  /* the free name: _2; a name taken at the creation: the next */
  a = send_tus_file("roll t.jpg", false, FILE_BYTES, upload);
  CHECK(a.status == 200 && strcmp(a.name, "roll t_2.jpg") == 0);
  CHECK(stored_is("/dav/roll%20t_2.jpg", FILE_BYTES));
  g_dav.tus_conflict = true;
  a = send_tus_file("c.jpg", false, 100, upload);
  CHECK(a.status == 200 && strcmp(a.name, "c_2.jpg") == 0);
  CHECK(stored_is("/dav/c_2.jpg", 100));
  CHECK(dav_find(&g_dav, "/dav/c.jpg") == NULL);
  /* the exact .jpg.txt: that name or 409 */
  a = send_tus_file("c_2.jpg.txt", true, 100, upload);
  CHECK(a.status == 200 && strcmp(a.name, "c_2.jpg.txt") == 0);
  a = send_tus_file("c_2.jpg.txt", true, 100, upload);
  CHECK(a.status == 409 && strstr(a.reason, "exists") != NULL);
}

static void test_tus_resume(void) {
  reset_tus();
  char upload[SC_UPLOAD_URL_MAX];
  target_upload_answer a =
    send_tus("d.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES, "");
  CHECK(a.status == 200);
  snprintf(upload, sizeof upload, "%s", a.upload);
  /* the second PATCH drops 1000 B in: 502, the upload URL kept */
  g_dav.drop_at = SEGMENT_BYTES + 1000;
  a = send_tus("d.jpg", false, FILE_BYTES, SEGMENT_BYTES, SEGMENT_BYTES,
               upload);
  CHECK(a.status == 502 && a.is_fatal == false);
  CHECK(strcmp(a.upload, upload) == 0);
  /* the page's retry: HEAD for Upload-Offset, the rest of the segment */
  a = send_tus("d.jpg", false, FILE_BYTES, SEGMENT_BYTES, SEGMENT_BYTES,
               upload);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  /* its answer lost: the retry finds it all there, no PATCH */
  uint32_t requests = g_dav.requests;
  a = send_tus("d.jpg", false, FILE_BYTES, SEGMENT_BYTES, SEGMENT_BYTES,
               upload);
  CHECK(a.status == 200 && a.offset == 2 * SEGMENT_BYTES);
  CHECK(g_dav.requests == requests + 1);
  a = send_tus("d.jpg", false, FILE_BYTES, 2 * SEGMENT_BYTES,
               FILE_BYTES - 2 * SEGMENT_BYTES, upload);
  CHECK(a.status == 200 && stored_is("/dav/d.jpg", FILE_BYTES));
  /* an offset the upload is not at: 409 */
  a = send_tus("e.jpg", false, FILE_BYTES, 0, SEGMENT_BYTES, "");
  CHECK(a.status == 200);
  snprintf(upload, sizeof upload, "%s", a.upload);
  a = send_tus("e.jpg", false, FILE_BYTES, 2 * SEGMENT_BYTES, 10, upload);
  CHECK(a.status == 409);
  /* the first PATCH lost after the creation: resumed by its URL at 0 */
  g_dav.drop_at = 500;
  a = send_tus("f.jpg", false, 5000, 0, 5000, "");
  CHECK(a.status == 502 && strncmp(a.upload, "http://10.0.0.2/data/", 21) == 0);
  snprintf(upload, sizeof upload, "%s", a.upload);
  a = send_tus("f.jpg", false, 5000, 0, 5000, upload);
  CHECK(a.status == 200 && stored_is("/dav/f.jpg", 5000));
}

static void test_tus_origin(void) {
  reset_tus();
  /* an upload URL on another origin: 422, no request at all */
  const char* other[] = {"http://evil.test/data/1", "https://10.0.0.2/data/1",
                         "http://10.0.0.2:8080/data/1", "data/1"};
  for(int i = 0; i < 4; i++) {
    target_upload_answer a = send_tus("o.jpg", false, 100, 50, 50, other[i]);
    CHECK(a.status == 422 && strstr(a.reason, "upload") != NULL);
  }
  CHECK(g_dav.requests == 0 && g_dav.connects == 0);
  /* the same origin outside the WebDAV path, any case: taken */
  target_upload_answer a = send_tus("o.jpg", false, 100, 0, 50, "");
  CHECK(a.status == 200);
  a = send_tus("o.jpg", false, 100, 50, 50, "http://10.0.0.2:80/data/1");
  CHECK(a.status == 200 && stored_is("/dav/o.jpg", 100));
  /* the server's Location on another origin: not followed (no PATCH,
   * the credentials stay) */
  g_dav.tus_origin = "http://evil.test";
  a = send_tus("p.jpg", false, 100, 0, 100, "");
  CHECK(a.status == 502 && strstr(a.reason, "another origin") != NULL);
  CHECK(a.upload[0] == 0);
  CHECK(dav_find(&g_dav, "/data/2")->length == 0);
  /* size= first, upload= later; upload= on another dialect */
  g_dav.tus_origin = "http://10.0.0.2";
  a = send_tus("q.jpg", false, 0, 0, 100, "");
  CHECK(a.status == 422 && strstr(a.reason, "size=") != NULL);
  a = send_tus("q.jpg", false, 200, 100, 100, "");
  CHECK(a.status == 422 && strstr(a.reason, "upload=") != NULL);
  target_segment q = {"nas", "q.jpg", false, 100, 0, g_file, 100, false,
                      "http://10.0.0.2/data/1"};
  target_upload(&q, &g_ops, &a);
  CHECK(a.status == 422 && strstr(a.reason, "tus") != NULL);
}

int main(void) {
  CHECK(mkdtemp(g_dir) != NULL);
  snprintf(g_path, sizeof g_path, "%s/connections.txt", g_dir);
  snprintf(g_legacy, sizeof g_legacy, "%s/target.txt", g_dir);
  write_text(g_path,
             "conn=nas\nname=NAS\nurl=http://10.0.0.2/dav\nuser=\n"
             "password=\nresume=content-range\n\n"
             "conn=one\nname=One\nurl=http://10.0.0.2\nuser=\n"
             "password=\nresume=none\n\n"
             "conn=new\nname=New\nurl=http://10.0.0.2\nuser=\n"
             "password=\nresume=untested\n\n"
             "conn=tus\nname=Cloud\nurl=http://10.0.0.2/dav\nuser=u\n"
             "password=p\nresume=tus\n\n");
  CHECK(target_init(g_path, g_legacy, is_idle, NULL) == 0);
  for(uint32_t i = 0; i < FILE_BYTES; i++) g_file[i] = (char)(i * 7 + i / 251);
  test_content_range();
  test_retry_a_segment();
  test_a_failed_first_segment();
  test_resume_none();
  test_refusals();
  test_resume_checks();
  test_busy();
  test_lost_first_answer();
  test_size_at_the_end();
  test_tus();
  test_tus_resume();
  test_tus_origin();
  dav_free(&g_dav);
  remove(g_path);
  rmdir(g_dir);
  return TEST_DONE();
}
