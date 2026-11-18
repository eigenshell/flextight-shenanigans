/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The WebDAV connections (output spec 11): connections.txt beside
 * ftwebd, read at start, written whole (0600) on each change; target.txt
 * imported once, when connections.txt is absent. /api/target stays as
 * the deprecated alias for the connection id "default". The password
 * never leaves through GET and is never logged. Controller only. */
#include "target.h"

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "net.h"
#include "sc_webdav.h"
#include "task.h"

/* connections.txt at its longest: 8 records with full fields (5264 B) */
#define CONNECTIONS_TEXT_MAX 6144
/* the deprecated alias's four-line view */
#define TARGET_TEXT_MAX 1024

static const char* g_path;
static const char* g_legacy_path;
static sc_connections g_connections;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
/* is a job in progress (the writes and the test refuse then): ftwebd's */
static bool (*g_is_busy)(void);
/* the TLS roots for the probe (ftwebd --ca-file) */
static const char* g_ca_file;

/* text holds the passwords: cleared before it goes out of scope */
static void wipe(char* text, size_t length) {
  volatile char* at = text;
  for(size_t i = 0; i < length; i++) at[i] = 0;
}

/* path read whole into text (capacity, NUL included): 0 with its
 * length, 1 when it is absent, -1 when it does not read or is too long */
static int32_t read_whole(const char* path, char* text, size_t capacity,
                          size_t* length) {
  FILE* file = http_fopen_read(path);
  if(file == NULL) return errno == ENOENT ? 1 : -1;
  size_t n = fread(text, 1, capacity - 1, file);
  bool is_whole = feof(file) != 0 && ferror(file) == 0;
  fclose(file);
  text[n] = 0;
  *length = n;
  return is_whole ? 0 : -1;
}

/* the file: written whole, synced, 0600 from its first byte (lock held) */
static int32_t store_list(const sc_connections* list) {
  char text[CONNECTIONS_TEXT_MAX];
  size_t n = sc_connections_format(list, true, text, sizeof text);
  int32_t rc = 0;
  if(list->count > 0 && n == 0) rc = -1;
  if(rc == 0 && task_sync_file_mode(g_path, text, n, 0600) != 0) rc = -1;
  wipe(text, sizeof text);
  return rc;
}

/* target.txt -> the one "default" connection, once */
static int32_t import_legacy(const char* text, size_t length) {
  char reason[SC_REASON_MAX];
  sc_target old;
  memset(&g_connections, 0, sizeof g_connections);
  if(sc_target_parse(text, length, &old, reason) != 0) {
    /* reason names the key, never the value */
    fprintf(stderr, "ftwebd: %s: %s; not started\n", g_legacy_path, reason);
    return -1;
  }
  if(old.url[0] != 0) {
    sc_connection* connection = &g_connections.items[0];
    snprintf(connection->id, sizeof connection->id, "default");
    snprintf(connection->name, sizeof connection->name, "default");
    connection->target = old;
    g_connections.count = 1;
  }
  wipe((char*)&old, sizeof old);
  if(store_list(&g_connections) != 0) {
    fprintf(stderr, "ftwebd: %s: cannot write\n", g_path);
    return -1;
  }
  return 0;
}

int32_t target_init(const char* path, const char* legacy_path,
                    bool (*is_busy)(void), const char* ca_file) {
  char reason[SC_REASON_MAX], text[CONNECTIONS_TEXT_MAX];
  size_t n = 0;
  g_path = path;
  g_legacy_path = legacy_path;
  g_is_busy = is_busy;
  g_ca_file = ca_file;
  memset(&g_connections, 0, sizeof g_connections);
  int32_t rc = read_whole(path, text, sizeof text, &n);
  if(rc < 0) {
    fprintf(stderr, "ftwebd: %s: too long or unreadable; not started\n", path);
    wipe(text, sizeof text);
    return -1;
  }
  if(rc == 0) {
    if(sc_connections_parse(text, n, &g_connections, reason) != 0) {
      fprintf(stderr, "ftwebd: %s: %s; not started\n", path, reason);
      wipe(text, sizeof text);
      return -1;
    }
    wipe(text, sizeof text);
    return 0;
  }
  rc = read_whole(legacy_path, text, sizeof text, &n);
  if(rc < 0) {
    fprintf(stderr, "ftwebd: %s: too long or unreadable; not started\n",
            legacy_path);
    wipe(text, sizeof text);
    return -1;
  }
  if(rc == 0) {
    int32_t imported = import_legacy(text, n);
    wipe(text, sizeof text);
    return imported;
  }
  wipe(text, sizeof text);
  return 0;
}

void target_list(sc_connections* copy) {
  pthread_mutex_lock(&g_mu);
  *copy = g_connections;
  pthread_mutex_unlock(&g_mu);
}

int32_t target_connection_get(const char* id, sc_target* copy) {
  pthread_mutex_lock(&g_mu);
  const sc_connection* found = sc_connections_find(&g_connections, id);
  if(found != NULL) *copy = found->target;
  pthread_mutex_unlock(&g_mu);
  return found != NULL ? 0 : -1;
}

int32_t target_set_resume(const char* id, const sc_target* probed,
                          sc_resume_dialect resume) {
  int32_t rc = -2;
  pthread_mutex_lock(&g_mu);
  const sc_connection* found = sc_connections_find(&g_connections, id);
  if(found != NULL) {
    bool is_same = strcmp(found->target.url, probed->url) == 0 &&
                   strcmp(found->target.user, probed->user) == 0;
    if(is_same) {
      /* safe: found points into g_connections.items */
      uint32_t index = (uint32_t)(found - g_connections.items);
      sc_connections next = g_connections;
      next.items[index].target.resume = resume;
      rc = store_list(&next);
      if(rc == 0) g_connections = next;
      wipe((char*)&next, sizeof next);
    }
  }
  pthread_mutex_unlock(&g_mu);
  return rc;
}

/* the list as GET returns it: the password only as set or unset */
static void send_list(http_conn* s, int code) {
  char text[CONNECTIONS_TEXT_MAX];
  sc_connections copy;
  target_list(&copy);
  size_t n = sc_connections_format(&copy, false, text, sizeof text);
  wipe((char*)&copy, sizeof copy);
  http_send(s, code, "text/plain", text, n);
}

/* the deprecated alias's four-line view of "default" (empty when there
 * is none) */
static void send_alias_view(http_conn* s) {
  char text[TARGET_TEXT_MAX];
  sc_target copy;
  if(target_connection_get("default", &copy) != 0) {
    memset(&copy, 0, sizeof copy);
  }
  size_t n = sc_target_format(&copy, false, text, sizeof text);
  wipe((char*)&copy, sizeof copy);
  http_send(s, 200, "text/plain", text, n);
}

static bool is_create(const http_req* r) {
  char value[8];
  return http_param(r->query, "create", value, sizeof value) == 0;
}

static void put_connection(http_conn* s, const http_req* r, const char* id) {
  char reason[SC_REASON_MAX];
  if(g_is_busy()) {
    http_error(s, 409, "busy: a job is in progress");
    return;
  }
  bool is_new = is_create(r);
  pthread_mutex_lock(&g_mu);
  bool is_there = sc_connections_find(&g_connections, id) != NULL;
  if(is_new && is_there) {
    pthread_mutex_unlock(&g_mu);
    http_error(s, 409, "id: exists");
    return;
  }
  if(is_new == false && is_there == false) {
    pthread_mutex_unlock(&g_mu);
    http_error(s, 404, "no such connection");
    return;
  }
  sc_connections next = g_connections;
  int32_t rc =
    sc_connections_put(&next, id, r->body ? r->body : "", r->nbody, reason);
  if(rc == 0 && store_list(&next) != 0) rc = -2;
  if(rc == 0) g_connections = next;
  pthread_mutex_unlock(&g_mu);
  wipe((char*)&next, sizeof next);
  if(rc == -2) {
    http_error(s, 500, "cannot write connections.txt");
    return;
  }
  if(rc != 0) {
    http_error(s, 422, reason);
    return;
  }
  send_list(s, is_new ? 201 : 200);
}

static void delete_connection(http_conn* s, const char* id) {
  int32_t rc = -1;
  if(g_is_busy()) {
    http_error(s, 409, "busy: a job is in progress");
    return;
  }
  pthread_mutex_lock(&g_mu);
  if(sc_connections_find(&g_connections, id) != NULL) {
    sc_connections next = g_connections;
    rc = sc_connections_remove(&next, id);
    if(rc == 0 && store_list(&next) != 0) rc = -2;
    if(rc == 0) g_connections = next;
    wipe((char*)&next, sizeof next);
  }
  pthread_mutex_unlock(&g_mu);
  if(rc == -1) {
    http_error(s, 404, "no such connection");
    return;
  }
  if(rc == -2) {
    http_error(s, 500, "cannot write connections.txt");
    return;
  }
  http_json(s, 200, "{\"ok\":true}");
}

/* the probe over a copy of the connection's target; what it finds is
 * stored. Refused during a job, so the job's transport is never shared
 * (net.h). */
static void test_connection(http_conn* s, const char* id) {
  if(g_is_busy()) {
    http_error(s, 409, "busy: a job is in progress");
    return;
  }
  sc_target copy;
  if(target_connection_get(id, &copy) != 0) {
    http_error(s, 404, "no such connection");
    return;
  }
  sc_net_ops ops = net_posix_ops(g_ca_file);
  sc_resume_dialect resume = SC_RESUME_UNTESTED;
  char reason[SC_REASON_MAX], escaped[SC_REASON_MAX * 2];
  sc_upload_result r = sc_webdav_probe(&copy, &ops, &resume, reason);
  wipe(copy.password, sizeof copy.password);
  int32_t stored = r == SC_UPLOAD_OK ? target_set_resume(id, &copy, resume) : 0;
  if(stored == -2) {
    snprintf(reason, sizeof reason, "connection changed during the test");
  }
  if(r != SC_UPLOAD_OK || stored == -2) {
    json_esc(escaped, sizeof escaped, reason);
    http_json(s, 200, "{\"ok\":false,\"error\":%s}", escaped);
    return;
  }
  if(stored != 0) {
    http_error(s, 500, "cannot write connections.txt");
    return;
  }
  http_json(s, 200, "{\"ok\":true,\"resume\":\"%s\"}",
            sc_target_resume_word(resume));
}

/* the relay's receive bound: the page retries, Sancho does not */
#define UPLOAD_IO_TIMEOUT_MS 10000

static bool is_unreserved(unsigned char c) {
  return (c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') ||
         c == '-' ||
         c == '.' ||
         c == '_' ||
         c == '~';
}

/* name as the request line carries it: all but the unreserved as %XX.
 * 0, or -1 when it does not fit */
static int32_t encode_name(const char* name, char* out, size_t capacity) {
  static const char HEX[] = "0123456789ABCDEF";
  size_t at = 0;
  for(const unsigned char* c = (const unsigned char*)name; *c != 0; c++) {
    if(at + 4 > capacity) return -1;
    if(is_unreserved(*c)) {
      out[at++] = (char)*c;
      continue;
    }
    out[at++] = '%';
    out[at++] = HEX[*c >> 4];
    out[at++] = HEX[*c & 15];
  }
  out[at] = 0;
  return 0;
}

static int hex_value(char c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/* encode_name's text back (cut at capacity) */
static void decode_name(const char* text, char* out, size_t capacity) {
  size_t at = 0;
  for(const char* c = text; *c != 0 && at + 1 < capacity; c++) {
    int high = c[0] == '%' ? hex_value(c[1]) : -1;
    int low = high >= 0 ? hex_value(c[2]) : -1;
    if(low >= 0) {
      out[at++] = (char)(high * 16 + low);
      c += 2;
    } else {
      out[at++] = *c;
    }
  }
  out[at] = 0;
}

/* a file at the connection's root: printable UTF-8 bytes, no '/', backslash
 * or leading '.', at most TARGET_NAME_MAX - 8 bytes (room for _99) */
static bool is_name_ok(const char* name) {
  size_t length = strlen(name);
  if(length == 0 || length > TARGET_NAME_MAX - 8 || name[0] == '.') {
    return false;
  }
  for(size_t i = 0; i < length; i++) {
    unsigned char c = (unsigned char)name[i];
    if(c < ' ' || c == 0x7f || c == '/' || c == '\\') return false;
  }
  return true;
}

/* the segment's bytes, from the request body */
static void from_segment(void* context, uint64_t offset, uint8_t* buffer,
                         size_t length) {
  const target_segment* segment = context;
  memcpy(buffer, segment->bytes + offset, length);
}

static void refuse(target_upload_answer* a, int status, const char* reason) {
  a->status = status;
  snprintf(a->reason, sizeof a->reason, "%s", reason);
}

/* the segment against the connection's resume: 0, or the refusal */
static int checked(const target_segment* q, const sc_target* target,
                   target_upload_answer* a) {
  if(target->url[0] == 0) {
    refuse(a, 422, "connection: no url");
    return 422;
  }
  if(target->resume == SC_RESUME_UNTESTED) {
    refuse(a, 422, "connection: not tested: Test it in Setup");
    return 422;
  }
  if(is_name_ok(q->name) == false) {
    refuse(a, 422, "name: printable, no '/', not starting with '.'");
    return 422;
  }
  /* size 0: the total not known yet, the segment not the last */
  bool is_sized = q->size > 0;
  bool is_range_ok = q->length > 0 &&
                     q->length <= HTTP_BODY_MAX &&
                     (is_sized == false || (q->offset < q->size &&
                                            q->length <= q->size - q->offset));
  if(is_range_ok == false) {
    refuse(a, 422, "segment: 1..256 KiB within size from offset");
    return 422;
  }
  if(target->resume == SC_RESUME_NONE && is_sized == false) {
    refuse(a, 422, "segment: size= on the one request (no partial PUT)");
    return 422;
  }
  if(target->resume == SC_RESUME_NONE && q->size > HTTP_BODY_MAX) {
    refuse(a, 413, "file too large for this connection: it lacks partial PUT");
    return 413;
  }
  if(target->resume == SC_RESUME_NONE && q->length != q->size) {
    refuse(a, 422, "segment: the whole file in one request (no partial PUT)");
    return 422;
  }
  bool has_upload = q->upload != NULL && q->upload[0] != 0;
  if(target->resume != SC_RESUME_TUS && has_upload) {
    refuse(a, 422, "segment: upload= only on a tus connection");
    return 422;
  }
  if(target->resume != SC_RESUME_TUS) return 0;
  if(has_upload == false && is_sized == false) {
    refuse(a, 422, "segment: size= on the first tus segment");
    return 422;
  }
  if(q->offset > 0 && has_upload == false) {
    refuse(a, 422, "segment: upload= on a later tus segment");
    return 422;
  }
  /* no request goes to another origin: the credentials stay ours */
  if(has_upload && sc_webdav_same_origin(target->url, q->upload) == false) {
    refuse(a, 422, "upload: not on the connection's scheme, host and port");
    return 422;
  }
  return 0;
}

/* a failed step's answer: 409 for an exact name taken, else 502 */
static void failed(const sc_upload* u, sc_upload_result r, const char* reason,
                   target_upload_answer* a) {
  bool is_taken = u->is_conflict || (u->config.is_exact && u->suffix > 1);
  refuse(a, is_taken ? 409 : 502, reason);
  a->is_fatal = r == SC_UPLOAD_FATAL;
}

void target_upload(const target_segment* segment, const sc_net_ops* net,
                   target_upload_answer* answer) {
  const target_segment* q = segment;
  target_upload_answer* a = answer;
  memset(a, 0, sizeof *a);
  sc_target copy;
  if(target_connection_get(q->id, &copy) != 0) {
    refuse(a, 404, "no such connection");
    return;
  }
  char path[TARGET_NAME_MAX * 3], reason[SC_REASON_MAX];
  if(checked(q, &copy, a) != 0) {
    wipe(copy.password, sizeof copy.password);
    return;
  }
  if(encode_name(q->name, path, sizeof path) != 0) {
    wipe(copy.password, sizeof copy.password);
    refuse(a, 422, "name: too long");
    return;
  }
  sc_upload_config config;
  memset(&config, 0, sizeof config);
  config.target = &copy;
  config.net = net;
  config.io_timeout_ms = UPLOAD_IO_TIMEOUT_MS;
  config.is_exact = q->is_exact;
  /* Sancho keeps no state between requests (decision 16), so what is
   * there decides, and a file whose bytes differ is never overwritten.
   * A later offset: the file must hold offset bytes, or offset plus a
   * first part of this segment (an earlier try, cut or its answer
   * lost: compared, then written on or answered as landed); else 409.
   * Offset 0 with again=1 (the page's retry after it lost the answer):
   * a taken name already holding exactly this segment is that lost
   * write, its name answered, nothing written; so no orphan and _2,
   * and an exact .jpg.txt does not 409 over itself. Other bytes there:
   * the next free name, or 409 when exact. */
  bool has_upload = q->upload != NULL && q->upload[0] != 0;
  if(q->is_again || q->offset > 0 || has_upload) {
    config.landed_source = from_segment;
    config.landed_context = (void*)q;
    config.landed_length = q->length;
  }
  /* about 6 KiB: on the request's thread, wiped below */
  sc_upload u;
  bool is_tus = copy.resume == SC_RESUME_TUS;
  /* tus: a segment with its upload URL resumes it (offset 0 too: the
   * first PATCH lost after the creation) */
  bool is_created = is_tus && has_upload;
  bool is_first = q->offset == 0 && is_created == false;
  bool is_last = q->offset + q->length == q->size;
  /* a size not known yet: this request's end is the total so far */
  uint64_t total = q->size > 0 ? q->size : q->offset + q->length;
  sc_upload_result r;
  if(is_tus && is_created == false) {
    r = sc_upload_tus_begin(&u, &config, path, q->size, reason);
  } else if(is_tus) {
    r =
      sc_upload_tus_resume(&u, &config, q->upload, q->size, q->offset, reason);
  } else if(is_first) {
    r = sc_upload_begin(&u, &config, path, total, reason);
  } else {
    r = sc_upload_resume(&u, &config, path, total, q->offset, reason);
  }
  if(r == SC_UPLOAD_OK && u.is_landed == false) {
    r = sc_upload_segment(&u, q->length, from_segment, (void*)q, reason);
  }
  /* tus: the total is the upload's (its HEAD's, on a later segment) */
  if(is_tus) is_last = u.acknowledged == u.total;
  if(r == SC_UPLOAD_OK && is_last) r = sc_upload_end(&u, reason);
  if(is_tus) snprintf(a->upload, sizeof a->upload, "%s", u.location);
  if(r == SC_UPLOAD_OK) {
    a->status = 200;
    a->offset = q->offset + q->length;
    /* a later tus segment's name: the page's (the upload URL names it) */
    if(is_tus && is_first == false) {
      snprintf(a->name, sizeof a->name, "%s", q->name);
    } else {
      decode_name(u.path, a->name, sizeof a->name);
    }
    if(is_last == false) sc_upload_release(&u);
  } else if(is_first) {
    /* a partial first PUT is ours: the page's retry picks a name again */
    failed(&u, r, reason, a);
    sc_upload_cancel(&u);
  } else {
    /* the bytes before offset stay for the page's retry */
    failed(&u, r, reason, a);
    sc_upload_release(&u);
  }
  wipe(copy.password, sizeof copy.password);
  wipe((char*)&u, sizeof u);
}

/* a query number (decimal, the whole value); 0, or -1 */
static int32_t query_u64(const char* query, const char* key, uint64_t* out) {
  char text[24], *end;
  if(http_param(query, key, text, sizeof text) != 0 || text[0] == 0) return -1;
  if(text[0] < '0' || text[0] > '9') return -1;
  errno = 0;
  unsigned long long n = strtoull(text, &end, 10);
  if(*end != 0 || errno != 0) return -1;
  *out = (uint64_t)n;
  return 0;
}

void target_upload_relay(const target_segment* segment,
                         target_upload_answer* answer) {
  /* an archive upload (or a probe) holds the one connection for a whole
   * file: refused at once, the page retries, rather than wait for it */
  if(net_try_hold() != 0) {
    memset(answer, 0, sizeof *answer);
    refuse(answer, 409, "busy");
    return;
  }
  sc_net_ops ops = net_held_ops(g_ca_file);
  target_upload(segment, &ops, answer);
  net_release();
}

static void upload_route(http_conn* s, const http_req* r, const char* id) {
  char name[TARGET_NAME_MAX], exact[4], again[4], upload[SC_UPLOAD_URL_MAX];
  target_segment q;
  memset(&q, 0, sizeof q);
  q.id = id;
  q.name = name;
  upload[0] = 0;
  bool has_upload = http_param(r->query, "upload", upload, sizeof upload) == 0;
  if(has_upload && strlen(upload) + 1 >= sizeof upload) {
    http_error(s, 422, "upload: too long");
    return;
  }
  q.upload = upload;
  char size[24];
  bool has_size = http_param(r->query, "size", size, sizeof size) == 0;
  bool is_query_ok =
    http_param(r->query, "name", name, sizeof name) == 0 &&
    (has_size == false || query_u64(r->query, "size", &q.size) == 0) &&
    query_u64(r->query, "offset", &q.offset) == 0;
  if(is_query_ok == false) {
    http_error(s, 422, "query: name=, offset=[, size=]");
    return;
  }
  q.is_exact = http_param(r->query, "exact", exact, sizeof exact) == 0 &&
               strcmp(exact, "1") == 0;
  q.is_again = http_param(r->query, "again", again, sizeof again) == 0 &&
               strcmp(again, "1") == 0;
  q.bytes = r->body != NULL ? r->body : "";
  q.length = r->nbody;
  target_upload_answer a;
  target_upload_relay(&q, &a);
  char escaped[SC_REASON_MAX * 2], url[SC_UPLOAD_URL_MAX * 2 + 16];
  url[0] = 0;
  if(a.upload[0] != 0) {
    char text[SC_UPLOAD_URL_MAX * 2];
    json_esc(text, sizeof text, a.upload);
    snprintf(url, sizeof url, ",\"upload\":%s", text);
  }
  if(a.status == 200) {
    json_esc(escaped, sizeof escaped, a.name);
    http_json(s, 200, "{\"name\":%s,\"offset\":%" PRIu64 "%s}", escaped,
              a.offset, url);
    return;
  }
  json_esc(escaped, sizeof escaped, a.reason);
  http_json(s, a.status, "{\"error\":%s,\"fatal\":%s%s}", escaped,
            a.is_fatal ? "true" : "false", url);
}

/* PUT /api/target: the alias's url is required, so an empty body no
 * longer clears the target; DELETE /api/connections/default does */
static void put_alias(http_conn* s, const http_req* r) {
  char reason[SC_REASON_MAX];
  if(g_is_busy()) {
    http_error(s, 409, "busy: a job is in progress");
    return;
  }
  pthread_mutex_lock(&g_mu);
  const sc_connection* found = sc_connections_find(&g_connections, "default");
  sc_target current;
  if(found != NULL) {
    current = found->target;
  } else {
    memset(&current, 0, sizeof current);
  }
  sc_target merged;
  int32_t rc = sc_target_merge(&current, r->body ? r->body : "", r->nbody,
                               &merged, reason);
  if(rc == 0 && merged.url[0] == 0) {
    snprintf(reason, SC_REASON_MAX, "url: required");
    rc = -1;
  }
  if(rc != 0) {
    pthread_mutex_unlock(&g_mu);
    wipe((char*)&current, sizeof current);
    wipe((char*)&merged, sizeof merged);
    http_error(s, 422, reason);
    return;
  }
  sc_connections next = g_connections;
  if(found == NULL) {
    /* the alias's body has no name: the record is "default" */
    char injected
      [SC_TARGET_URL_MAX + SC_TARGET_USER_MAX + SC_TARGET_PASSWORD_MAX + 64];
    int written = snprintf(injected, sizeof injected,
                           "name=default\nurl=%s\nuser=%s\npassword=%s\n",
                           merged.url, merged.user, merged.password);
    /* safe: the fields bound the text well below injected's size */
    rc = written < 0 || (size_t)written >= sizeof injected
           ? -1
           : sc_connections_put(&next, "default", injected, (size_t)written,
                                reason);
    wipe(injected, sizeof injected);
  } else {
    rc = sc_connections_put(&next, "default", r->body ? r->body : "", r->nbody,
                            reason);
  }
  if(rc == 0 && store_list(&next) != 0) rc = -2;
  if(rc == 0) g_connections = next;
  pthread_mutex_unlock(&g_mu);
  wipe((char*)&current, sizeof current);
  wipe((char*)&merged, sizeof merged);
  wipe((char*)&next, sizeof next);
  if(rc == -2) {
    http_error(s, 500, "cannot write connections.txt");
    return;
  }
  if(rc != 0) {
    http_error(s, 422, reason);
    return;
  }
  send_alias_view(s);
}

static void test_alias(http_conn* s) {
  if(g_is_busy()) {
    http_error(s, 409, "busy: a job is in progress");
    return;
  }
  sc_target copy;
  if(target_connection_get("default", &copy) != 0) {
    http_error(s, 422, "no target saved");
    return;
  }
  if(copy.url[0] == 0) {
    wipe(copy.password, sizeof copy.password);
    http_error(s, 422, "no target saved");
    return;
  }
  sc_net_ops ops = net_posix_ops(g_ca_file);
  sc_resume_dialect resume = SC_RESUME_UNTESTED;
  char reason[SC_REASON_MAX], escaped[SC_REASON_MAX * 2];
  sc_upload_result r = sc_webdav_probe(&copy, &ops, &resume, reason);
  wipe(copy.password, sizeof copy.password);
  int32_t stored =
    r == SC_UPLOAD_OK ? target_set_resume("default", &copy, resume) : 0;
  if(stored == -2) {
    snprintf(reason, sizeof reason, "target changed during the test");
  }
  if(r != SC_UPLOAD_OK || stored == -2) {
    json_esc(escaped, sizeof escaped, reason);
    http_json(s, 200, "{\"ok\":false,\"error\":%s}", escaped);
    return;
  }
  if(stored != 0) {
    http_error(s, 500, "cannot write connections.txt");
    return;
  }
  http_json(s, 200, "{\"ok\":true,\"resume\":\"%s\"}",
            sc_target_resume_word(resume));
}

static void alias_route(http_conn* s, const http_req* r, int n, char** seg,
                        int get, int put, int post) {
  if(n == 2 && get) {
    send_alias_view(s);
  } else if(n == 2 && put) {
    put_alias(s, r);
  } else if(n == 3 && strcmp(seg[2], "test") == 0 && post) {
    test_alias(s);
  } else {
    http_error(s, 404, "not found");
  }
}

void target_route(http_conn* s, const http_req* r, int n, char** seg, int get,
                  int put, int post, int del) {
  if(strcmp(seg[1], "target") == 0) {
    alias_route(s, r, n, seg, get, put, post);
    return;
  }
  if(n == 2 && get) {
    send_list(s, 200);
  } else if(n == 3 && (put || del)) {
    if(put) {
      put_connection(s, r, seg[2]);
    } else {
      delete_connection(s, seg[2]);
    }
  } else if(n == 4 && post && strcmp(seg[3], "test") == 0) {
    test_connection(s, seg[2]);
  } else if(n == 4 && post && strcmp(seg[3], "upload") == 0) {
    upload_route(s, r, seg[2]);
  } else {
    http_error(s, 404, "not found");
  }
}
