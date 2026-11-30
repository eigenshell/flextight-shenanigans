/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_api's reply: a fixed one in one pull with its head (pinned), the
 * request's keep-alive kept; an error escaped; too long: 500; a
 * redirect; 304 without a length; pieces, several to a pull while a
 * whole one fits, a failed piece, a body short of or past its length;
 * chunked (pinned); memory released once; a state ended once (whole,
 * failed, replaced, dropped); a stream: its head, nothing now, bytes,
 * its end; the snapshot rendered live from a queue; the routes over a
 * fake platform (the session, the tasks, the scanner's files, the
 * streams handed back, the watchdog). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_focus.h"
#include "sc_api.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "test/ftest.h"

static sc_api_reply g_reply;
static char g_out[4096];

/* every pull of the reply into got (NUL-terminated); the last pull's
 * answer */
static int32_t pull_all(char* got, size_t capacity, int* pulls) {
  size_t length = 0;
  int32_t n;
  *pulls = 0;
  while((n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out)) > 0) {
    CHECK(length + (size_t)n < capacity);
    memcpy(got + length, g_out, (size_t)n);
    length += (size_t)n;
    (*pulls)++;
  }
  got[length] = 0;
  return n;
}

static void test_fixed(void) {
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_json(&g_reply, 200, "{\"token\":\"%s\",\"epoch\":%d}", "ab", 3);
  int32_t n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  /* pinned: the head and the body in one pull (one write) */
  const char* want =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Content-Length: 24\r\nCache-Control: no-store\r\n"
    "Connection: keep-alive\r\n\r\n{\"token\":\"ab\",\"epoch\":3}";
  CHECK(n == (int32_t)strlen(want) && memcmp(g_out, want, (size_t)n) == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);

  /* an error: the message escaped; a closing request */
  g_reply.head.is_keep_alive = false;
  sc_api_reply_error(&g_reply, 409, "say \"no\"\n");
  n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  CHECK(n > 0);
  g_out[n] = 0;
  CHECK(strstr(g_out, "HTTP/1.1 409 Conflict\r\n") == g_out);
  CHECK(strstr(g_out, "Connection: close\r\n") != NULL);
  CHECK(strstr(g_out, "\r\n\r\n{\"error\":\"say \\\"no\\\"\\u000a\"}") != NULL);

  /* too long for a fixed body: 500 */
  static char big[SC_API_FIXED_MAX + 1];
  memset(big, 'x', sizeof big);
  sc_api_reply_bytes(&g_reply, 200, "text/plain", NULL, big, sizeof big);
  CHECK(g_reply.head.code == 500);
  /* a long error is cut, still JSON; one of escapes at its longest fits */
  big[sizeof big - 1] = 0;
  sc_api_reply_error(&g_reply, 400, big);
  CHECK(g_reply.fixed_length < SC_API_FIXED_MAX);
  CHECK(memcmp(g_reply.fixed, "{\"error\":\"", 10) == 0);
  CHECK(memcmp(g_reply.fixed + g_reply.fixed_length - 2, "\"}", 2) == 0);
  memset(big, '\n', sizeof big - 1);
  sc_api_reply_error(&g_reply, 400, big);
  CHECK(g_reply.head.code == 400 &&
        memcmp(g_reply.fixed + g_reply.fixed_length - 2, "\"}", 2) == 0);

  /* a redirect: Location, no body */
  g_reply.head.is_keep_alive = false;
  sc_api_reply_redirect(&g_reply, "https://sancho.local/a?b");
  n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  g_out[n] = 0;
  CHECK(strstr(g_out, "HTTP/1.1 301 Moved Permanently\r\n") == g_out);
  CHECK(strstr(g_out, "Location: https://sancho.local/a?b\r\n") != NULL);
  CHECK(strstr(g_out, "Content-Length: 0\r\n") != NULL);
  CHECK(strcmp(g_out + n - 4, "\r\n\r\n") == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);

  /* 304: the ETag, no length, no body, the connection kept */
  g_reply.head.is_keep_alive = true;
  sc_api_reply_not_modified(&g_reply, "no-cache", "\"1-2\"");
  n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  g_out[n] = 0;
  CHECK(strstr(g_out, "HTTP/1.1 304 Not Modified\r\n") == g_out);
  CHECK(strstr(g_out, "ETag: \"1-2\"\r\n") != NULL);
  CHECK(strstr(g_out, "Content-Length") == NULL);
  CHECK(strstr(g_out, "Connection: keep-alive\r\n") != NULL);
  CHECK(strcmp(g_out + n - 4, "\r\n\r\n") == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);
}

/* the pieces' generator: count pieces of 2000 bytes, piece k all k;
 * fail_at: -1 there; its end counted */
typedef struct pieces {
  int next, count, fail_at, ends;
} pieces;

static int32_t next_piece(void* state, char* out, size_t capacity) {
  pieces* p = state;
  CHECK(capacity >= SC_API_PIECE_MAX);
  if(p->next == p->fail_at) return -1;
  if(p->next == p->count) return 0;
  memset(out, '0' + p->next, 2000);
  p->next++;
  return 2000;
}

static void end_pieces(void* state) { ((pieces*)state)->ends++; }

static void test_pieces(void) {
  static char got[16384];
  int pulls;
  pieces p = {0, 3, -1, 0};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_pieces(&g_reply, 200, "application/json", "no-store", 6000,
                      next_piece, end_pieces, &p);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  char* body = strstr(got, "\r\n\r\n") + 4;
  CHECK(strstr(got, "Content-Length: 6000\r\n") != NULL);
  CHECK(strstr(got, "Connection: keep-alive\r\n") != NULL);
  CHECK(strlen(body) == 6000 &&
        body[0] == '0' &&
        body[2000] == '1' &&
        body[5999] == '2');
  /* the head and the first piece, then one a pull (a second will not fit
   * a whole SC_API_PIECE_MAX after the first), then the end */
  CHECK(pulls == 3);
  /* ended once, at the end */
  CHECK(p.ends == 1);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);
  CHECK(p.ends == 1);

  /* a piece that fails: the pull fails, the state ended */
  pieces r = {0, 3, 1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &r);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) > 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_FAILED);
  CHECK(r.ends == 1);
  /* short of its length, or past it: fails */
  pieces s = {0, 2, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &s);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_FAILED && s.ends == 1);
  pieces t = {0, 3, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 5000, next_piece,
                      end_pieces, &t);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_FAILED && t.ends == 1);

  /* replaced before it was sent, or dropped: ended once */
  pieces u = {0, 3, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &u);
  sc_api_reply_error(&g_reply, 500, "no");
  CHECK(u.ends == 1);
  pieces v = {0, 3, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &v);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) > 0);
  sc_api_reply_end(&g_reply);
  sc_api_reply_end(&g_reply);
  CHECK(v.ends == 1);
}

static void test_chunked(void) {
  static char got[16384];
  int pulls;
  pieces p = {0, 2, -1, 0};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_pieces(&g_reply, 200, "application/json", "no-store",
                      SC_HTTP_NO_LENGTH, next_piece, end_pieces, &p);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  /* pinned framing: 2000 = 0x7d0 */
  const char* head =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Cache-Control: no-store\r\nTransfer-Encoding: chunked\r\n"
    "Connection: keep-alive\r\n\r\n7d0\r\n";
  CHECK(strncmp(got, head, strlen(head)) == 0);
  char* at = got + strlen(head);
  CHECK(at[0] == '0' && at[1999] == '0');
  CHECK(strncmp(at + 2000, "\r\n7d0\r\n", 7) == 0);
  CHECK(at[2007] == '1' && at[4006] == '1');
  CHECK(strcmp(at + 4007, "\r\n0\r\n\r\n") == 0);
  CHECK(p.ends == 1);
  /* nothing at all: only the last chunk */
  pieces q = {0, 0, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, SC_HTTP_NO_LENGTH,
                      next_piece, end_pieces, &q);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  CHECK(strcmp(strstr(got, "\r\n\r\n") + 4, "0\r\n\r\n") == 0 && pulls == 1);
}

static int g_released;
static void release(void* bytes) {
  CHECK(strcmp(bytes, "held") == 0);
  g_released++;
}

static void test_memory(void) {
  static char got[16384];
  static char text[] = "held";
  int pulls;
  memset(&g_reply, 0, sizeof g_reply);
  sc_api_reply_memory(&g_reply, 200, "text/plain", NULL, text, 4, release);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  CHECK(strcmp(strstr(got, "\r\n\r\n") + 4, "held") == 0);
  CHECK(strstr(got, "Content-Length: 4\r\n") != NULL);
  CHECK(g_released == 1);
  /* replaced unsent: released all the same */
  sc_api_reply_memory(&g_reply, 200, "text/plain", NULL, text, 4, release);
  sc_api_reply_json(&g_reply, 200, "{}");
  CHECK(g_released == 2);
}

/* the stream: what it gives next (0 nothing, -1 the end) */
static int32_t g_stream_next;

static int32_t next_bytes(void* state, char* out, size_t capacity) {
  (void)state;
  (void)capacity;
  if(g_stream_next > 0) memset(out, 'e', (size_t)g_stream_next);
  return g_stream_next;
}

static void test_stream(void) {
  pieces ended = {0, 0, -1, 0};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_stream(&g_reply, 200, "text/event-stream", "no-store",
                      next_bytes, end_pieces, &ended);
  g_stream_next = 0;
  int32_t n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  g_out[n] = 0;
  /* its head first, alone; no length; it closes */
  CHECK(strstr(g_out, "Content-Type: text/event-stream\r\n") != NULL);
  CHECK(strstr(g_out, "Content-Length") == NULL);
  CHECK(strstr(g_out, "Transfer-Encoding") == NULL);
  CHECK(strstr(g_out, "Connection: close\r\n") != NULL);
  CHECK(strcmp(g_out + n - 4, "\r\n\r\n") == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) ==
        SC_API_PULL_NOTHING);
  g_stream_next = 10;
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == 10);
  CHECK(ended.ends == 0);
  g_stream_next = -1;
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_FAILED);
  CHECK(ended.ends == 1);
}

/* the chunked body of got, its chunks joined */
static void unchunk(const char* got, char* out) {
  const char* at = strstr(got, "\r\n\r\n") + 4;
  size_t length = 0;
  for(;;) {
    unsigned size = 0;
    CHECK(sscanf(at, "%x", &size) == 1);
    at = strstr(at, "\r\n") + 2;
    if(size == 0) break;
    memcpy(out + length, at, size);
    length += size;
    at += size + 2;
  }
  out[length] = 0;
}

static sc_task make_task(const char* name) {
  sc_task task;
  memset(&task, 0, sizeof task);
  snprintf(task.strip, sizeof task.strip, "a");
  snprintf(task.name, sizeof task.name, "%s", name);
  task.kind = SC_TASK_SHARE;
  task.window.x_um = 1200;
  task.window.y_um = 38500;
  task.window.w_um = 24600;
  task.window.h_um = 37000;
  task.window.ppi = 3200;
  task.window.bin = 1;
  task.focus.form = SC_FOCUS_OFFSET;
  task.focus.offset = -1180;
  snprintf(task.frames, sizeof task.frames, "3,4");
  return task;
}

static void test_snapshot(void) {
  static sc_queue queue;
  static sc_ledger ledger;
  static char got[16384], body[16384];
  sc_queue_config config;
  char reason[SC_REASON_MAX];
  uint32_t id;
  int pulls;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &ledger;
  sc_ledger_init(&ledger, 7);
  sc_queue_init(&queue, &config);

  /* an empty queue */
  memset(&g_reply, 0, sizeof g_reply);
  sc_api_reply_snapshot(&g_reply, &queue, 3, 7);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  unchunk(got, body);
  CHECK(strcmp(body,
               "{\"rev\":3,\"boot\":7,\"is_park_failed\":false,"
               "\"tasks\":[]}") == 0);
  /* two tasks: in id order, a comma between */
  sc_task a = make_task("w01"), b = make_task("w02");
  CHECK(sc_queue_add(&queue, &a, &id, reason) == SC_ADD_QUEUED && id == 1);
  CHECK(sc_queue_add(&queue, &b, &id, reason) == SC_ADD_QUEUED && id == 2);
  sc_api_reply_snapshot(&g_reply, &queue, 5, 7);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  unchunk(got, body);
  CHECK(strncmp(body,
                "{\"rev\":5,\"boot\":7,\"is_park_failed\":false,"
                "\"tasks\":[{\"id\":1,\"strip\":\"a\",",
                strlen("{\"rev\":5,\"boot\":7,\"is_park_failed\":false,"
                       "\"tasks\":[{\"id\":1,\"strip\":\"a\",")) == 0);
  CHECK(strstr(body, "\"name\":\"w01\"") != NULL);
  CHECK(strstr(body, "},{\"id\":2,") != NULL);
  CHECK(strcmp(body + strlen(body) - 2, "]}") == 0);
  /* live: a task deleted between pieces is not in the pieces after */
  sc_api_snapshot snapshot;
  char piece[SC_API_PIECE_MAX];
  sc_api_begin_snapshot(&snapshot, &queue, 6, 7);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) > 0);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) > 0);
  CHECK(strncmp(piece, "{\"id\":1,", 8) == 0);
  CHECK(sc_queue_delete(&queue, 2) == SC_DELETE_DROPPED);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) == 2 &&
        strcmp(piece, "]}") == 0);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) == 0);
  /* too small a buffer for a piece: it fails */
  sc_api_begin_snapshot(&snapshot, &queue, 6, 7);
  CHECK(sc_api_next_snapshot(&snapshot, piece, 100) == -1);
  sc_queue_destroy(&queue);
  sc_ledger_destroy(&ledger);
}

/* --- the routes, over a fake platform */

static uint32_t g_now_ms;
static char g_log[512];
static char g_stored_name[32];
static char g_stored[256];
static int g_checks;

static uint32_t fake_now(void* context) {
  (void)context;
  return g_now_ms;
}

static int32_t fake_random(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  for(size_t i = 0; i < n; i++) bytes[i] = (uint8_t)(0xa0 + i);
  return 0;
}

static void fake_log(void* context, const char* line) {
  (void)context;
  snprintf(g_log, sizeof g_log, "%s", line);
}

static int32_t fake_store(void* context, const char* name, const char* bytes,
                          size_t n) {
  (void)context;
  snprintf(g_stored_name, sizeof g_stored_name, "%s", name);
  snprintf(g_stored, sizeof g_stored, "%.*s", (int)n, bytes);
  return 0;
}

static void fake_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  sc_api_reply_bytes(reply, 200, "text/plain", "no-store", name, strlen(name));
}

static void fake_page(void* context, sc_api_reply* reply, const char* name,
                      const char* if_none_match) {
  (void)context;
  if(strcmp(if_none_match, "\"1\"") == 0) {
    sc_api_reply_not_modified(reply, "no-cache", "\"1\"");
    return;
  }
  sc_api_reply_bytes(reply, 200, "text/html", "no-cache", name, strlen(name));
  sc_api_reply_set_etag(reply, "\"1\"");
}

/* a file's text checked: "bad" is not one */
static int32_t fake_check(void* context, const char* name, const char* text,
                          size_t n, char* reason) {
  (void)context;
  (void)name;
  g_checks++;
  if(n == 3 && memcmp(text, "bad", 3) == 0) {
    snprintf(reason, SC_API_REASON_MAX, "line 1: not a lens");
    return -1;
  }
  return 0;
}

static int g_gone;
static void fake_gone(void* context) {
  (void)context;
  g_gone++;
}

static int32_t keep_nothing(void* context, const ft_focusmap* map) {
  (void)context;
  (void)map;
  return 0;
}

static const sc_platform FAKE = {NULL,       fake_now,    fake_random, fake_log,
                                 fake_store, fake_record, fake_page};

static sc_api g_api;
static sc_queue g_api_queue;
static sc_ledger g_api_ledger;
static sc_focusmap g_api_focusmap;
static sc_events g_api_events;
static char g_got[16384];
/* the next request's Last-Event-ID ("" none) */
static const char* g_last_event_id = "";

static sc_data g_api_data;

/* the API's config over the fake platform and the test's queue */
static sc_api_config make_config(uint32_t alive_ms) {
  sc_api_config config;
  memset(&config, 0, sizeof config);
  config.queue = &g_api_queue;
  config.ledger = &g_api_ledger;
  config.focusmap = &g_api_focusmap;
  config.events = &g_api_events;
  config.platform = &FAKE;
  config.alive_ms = alive_ms;
  config.version = "1.2.3";
  config.check_file = fake_check;
  config.data = &g_api_data;
  config.ping_ms = 1000;
  config.gone = fake_gone;
  return config;
}

/* method target (with its ?query) routed with token and body, the reply
 * pulled whole into g_got (its body de-chunked when chunked) */
static sc_api_route_result route(const char* method, const char* target,
                                 const char* token, const char* body,
                                 bool is_websocket) {
  char path[256];
  const char* query = strchr(target, '?');
  size_t path_length =
    query != NULL ? (size_t)(query - target) : strlen(target);
  snprintf(path, sizeof path, "%.*s", (int)path_length, target);
  sc_api_request request = {method,       path, query != NULL ? query + 1 : "",
                            token,        "",   g_last_event_id,
                            is_websocket, body, strlen(body)};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  g_got[0] = 0;
  sc_api_route_result result = sc_api_route(&g_api, &request, &g_reply);
  if(result != SC_API_REPLIED) return result;
  int pulls;
  CHECK(pull_all(g_got, sizeof g_got, &pulls) == SC_API_PULL_DONE);
  if(strstr(g_got, "Transfer-Encoding: chunked") != NULL) {
    static char text[16384];
    unchunk(g_got, text);
    char* at = strstr(g_got, "\r\n\r\n") + 4;
    snprintf(at, sizeof g_got - (size_t)(at - g_got), "%s", text);
  }
  return result;
}

/* the reply's status */
static int code(void) {
  int status = 0;
  sscanf(g_got, "HTTP/1.1 %d", &status);
  return status;
}

static const char* body(void) { return strstr(g_got, "\r\n\r\n") + 4; }

/* the Python tests' window (tests/test_ftwebd.py WINDOW), its frames */
static const char TASK_JSON[] =
  "{\"strip\":\"a\",\"kind\":\"share\",\"name\":\"w01\","
  "\"window\":{\"x\":5000,\"y\":5000,\"w\":2000,\"h\":1000,\"ppi\":1000,"
  "\"bin\":0},\"focus\":{\"offset\":0},\"frames\":[3,4],\"then\":\"home\"}";

static void test_routes(void) {
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_api_config api = make_config(1000);
  g_now_ms = 5000;
  sc_api_init(&g_api, &api);
  /* the first session event: no controller */
  CHECK(sc_events_top(&g_api_events) == 1);

  /* the page's files, by name; its ETag; POST: 405; elsewhere: 404 */
  CHECK(route("GET", "/", "", "", false) == SC_API_REPLIED && code() == 200);
  CHECK(strcmp(body(), "index.html") == 0 &&
        strstr(g_got, "ETag: \"1\"\r\n") != NULL);
  route("GET", "/app.js", "", "", false);
  CHECK(strcmp(body(), "app.js") == 0);
  route("POST", "/", "", "", false);
  CHECK(code() == 405);
  route("GET", "/nope/x", "", "", false);
  CHECK(code() == 404);

  /* a viewer's: the version; a controller's route without a token: 401 */
  route("GET", "/api/status", "", "", false);
  CHECK(code() == 200 && strcmp(body(), "{\"version\":\"1.2.3\"}") == 0);
  route("POST", "/api/tasks", "", TASK_JSON, false);
  CHECK(code() == 401);

  /* the claim: a token from the random bytes, epoch 1, a session event */
  route("POST", "/api/session", "", "", false);
  CHECK(code() == 200);
  CHECK(strcmp(body(),
               "{\"token\":\"a0a1a2a3a4a5a6a7a8a9aaabacadaeaf\","
               "\"epoch\":1}") == 0);
  CHECK(sc_events_top(&g_api_events) == 2);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  /* another device's claim: held; a wrong token: 403 */
  route("POST", "/api/session", "", "", false);
  CHECK(code() == 409 && strstr(body(), "held") != NULL);
  route("POST", "/api/tasks", "beef", TASK_JSON, false);
  CHECK(code() == 403);

  /* a task: queued, in the snapshot */
  route("POST", "/api/tasks", token, TASK_JSON, false);
  CHECK(code() == 202 && strcmp(body(), "{\"id\":1}") == 0);
  route("GET", "/api/tasks", "", "", false);
  CHECK(code() == 200 && strstr(body(), "\"name\":\"w01\"") != NULL);
  CHECK(strncmp(body(), "{\"rev\":2,\"boot\":7,", 18) == 0);
  route("POST", "/api/tasks", token, "{", false);
  CHECK(code() == 422);
  route("PUT", "/api/tasks/1/focus", token, "{\"offset\":3}", false);
  CHECK(code() == 409);
  route("PUT", "/api/tasks/x/focus", token, "{}", false);
  CHECK(code() == 404);
  route("DELETE", "/api/tasks", token, "", false);
  CHECK(code() == 422);

  /* the streams: the transport's */
  CHECK(route("GET", "/api/tasks/events", "", "", false) == SC_API_EVENTS);
  CHECK(route("GET", "/api/data", "", "", true) == SC_API_DATA);
  CHECK(route("GET", "/api/data", "", "", false) == SC_API_REPLIED &&
        code() == 400);

  /* the scanner's files: checked, then stored; GET from the platform */
  route("PUT", "/api/focus.txt", token, "bad", false);
  CHECK(code() == 422 && strstr(body(), "not a lens") != NULL);
  CHECK(g_stored_name[0] == 0);
  route("PUT", "/api/dmax.txt", token, "1 2", false);
  CHECK(code() == 200 &&
        strcmp(g_stored_name, "dmax.txt") == 0 &&
        strcmp(g_stored, "1 2") == 0 &&
        g_checks == 2);
  route("GET", "/api/focus.txt", token, "", false);
  CHECK(code() == 200 && strcmp(body(), "focus.txt") == 0);
  route("POST", "/api/focus.txt", token, "", false);
  CHECK(code() == 404);

  /* the focus map: its text chunked, its status, a bad line */
  route("GET", "/api/focusmap", token, "", false);
  CHECK(code() == 200 && strncmp(body(), "# focusmap 3\n", 13) == 0);
  route("GET", "/api/focusmap/status", token, "", false);
  CHECK(strcmp(body(),
               "{\"state\":\"missing\",\"records\":0,\"dirty\":false,"
               "\"store_failed\":false}") == 0);
  route("PUT", "/api/focusmap", token, "nonsense\n", false);
  CHECK(code() == 400);
  route("GET", "/api/ledger", "", "", false);
  CHECK(code() == 200 && strcmp(body(), "[]") == 0);

  /* the release: refused during a job */
  route("DELETE", "/api/session", token, "", false);
  CHECK(code() == 409 && strstr(body(), "busy") != NULL);

  /* the watchdog: the controller gone alive_ms during the job ends it,
   * said once; with nobody alive, gone */
  g_now_ms += 500;
  sc_api_tick(&g_api);
  CHECK(g_log[0] == 0 && g_gone == 0);
  g_now_ms += 1000;
  sc_api_tick(&g_api);
  CHECK(strcmp(g_log, "sancho: the controller is gone: the job ends") == 0);
  CHECK(g_gone == 1);
  CHECK(sc_api_touch(&g_api, "") == SC_API_NO_TOKEN);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

/* an event stream opened by token after waited_ms into reply: true,
 * filled */
static bool open_events(sc_api_reply* reply, const char* token,
                        uint32_t waited_ms) {
  sc_api_request request = {
    "GET", "/api/tasks/events", "", token, "", "", false, "", 0};
  memset(reply, 0, sizeof *reply);
  return sc_api_open_events(&g_api, &request, waited_ms, reply);
}

static void test_event_stream(void) {
  static sc_api_reply viewer, other, third, controller, newer;
  static char out[8192];
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_api_config api = make_config(900);
  g_now_ms = 5000;
  sc_api_init(&g_api, &api);
  sc_events_queue(&g_api_events);

  /* a viewer's: its head alone, then the latest session and queue
   * events, the queue's snapshot rendered in its event */
  CHECK(open_events(&viewer, "", 0));
  int32_t n = sc_api_reply_pull(&viewer, out, sizeof out);
  out[n] = 0;
  CHECK(strstr(out, "Content-Type: text/event-stream\r\n") != NULL &&
        strcmp(out + n - 4, "\r\n\r\n") == 0);
  n = sc_api_reply_pull(&viewer, out, sizeof out);
  out[n] = 0;
  const char* session_head = "id: 1\nevent: session\ndata: {\"rev\":1,";
  CHECK(strncmp(out, session_head, strlen(session_head)) == 0);
  CHECK(strstr(out,
               "id: 2\nevent: queue\ndata: {\"rev\":2,\"boot\":7,"
               "\"is_park_failed\":false,\"tasks\":[]}\n\n") != NULL);
  CHECK(strcmp(out + n - 2, "\n\n") == 0);
  /* nothing now; a line comes; a heartbeat (alive_ms / 3) of nothing:
   * the keep-alive comment */
  CHECK(sc_api_reply_pull(&viewer, out, sizeof out) == SC_API_PULL_NOTHING);
  sc_events_line(&g_api_events, 4, "hi");
  n = sc_api_reply_pull(&viewer, out, sizeof out);
  out[n] = 0;
  CHECK(
    strcmp(out, "id: 3\nevent: line\ndata: {\"id\":4,\"text\":\"hi\"}\n\n") ==
    0);
  g_now_ms += 299;
  CHECK(sc_api_reply_pull(&viewer, out, sizeof out) == SC_API_PULL_NOTHING);
  g_now_ms += 1;
  n = sc_api_reply_pull(&viewer, out, sizeof out);
  CHECK(n == 13 && memcmp(out, ": keepalive\n\n", 13) == 0);

  /* two viewers; a third asks until SC_CAPS_TAKE_WAIT_MS, then 503 */
  CHECK(open_events(&other, "", 0));
  CHECK(open_events(&third, "", 0) == false);
  CHECK(open_events(&third, "", SC_CAPS_TAKE_WAIT_MS - 1) == false);
  CHECK(open_events(&third, "", SC_CAPS_TAKE_WAIT_MS));
  CHECK(third.head.code == 503 && third.head.is_keep_alive == false);
  /* one ended: its slot free at once */
  sc_api_reply_end(&other);
  CHECK(open_events(&third, "", 0) && third.body == SC_API_BODY_STREAM);
  sc_api_reply_end(&third);

  /* the controller's: it keeps the controller alive; a newer one asks
   * the older to let go, which ends at its next pull, then is granted */
  route("POST", "/api/session", "", "", false);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  CHECK(open_events(&controller, token, 0));
  CHECK(g_api.session.open_streams == 1);
  CHECK(open_events(&newer, token, 0) == false);
  CHECK(sc_api_reply_pull(&controller, out, sizeof out) > 0);
  CHECK(sc_api_reply_pull(&controller, out, sizeof out) == SC_API_PULL_FAILED);
  CHECK(g_api.session.open_streams == 0);
  CHECK(open_events(&newer, token, 50) && newer.body == SC_API_BODY_STREAM);
  CHECK(g_api.session.open_streams == 1);
  /* the events stopped: every stream's pull fails */
  sc_events_stop(&g_api_events);
  CHECK(sc_api_reply_pull(&newer, out, sizeof out) > 0);
  CHECK(sc_api_reply_pull(&newer, out, sizeof out) == SC_API_PULL_FAILED);
  CHECK(sc_api_reply_pull(&viewer, out, sizeof out) == SC_API_PULL_FAILED);
  CHECK(g_api.session.open_streams == 0);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

/* a client's frame (masked, as a page's are) of opcode and n bytes */
static size_t client_frame(uint8_t opcode, const char* payload, size_t n,
                           uint8_t* out) {
  static const uint8_t mask[4] = {0x11, 0x22, 0x33, 0x44};
  out[0] = (uint8_t)(0x80 | opcode);
  out[1] = (uint8_t)(0x80 | n);
  memcpy(out + 2, mask, 4);
  for(size_t i = 0; i < n; i++)
    out[6 + i] = (uint8_t)(payload[i] ^ mask[i % 4]);
  return 6 + n;
}

/* text as the page sends it, into socket */
static void say_text(sc_api_socket* socket, const char* text) {
  uint8_t frame[160];
  size_t n = client_frame(0x1, text, strlen(text), frame);
  sc_api_socket_received(socket, frame, n);
}

/* the close frame in out[0..n): its code */
static int close_code_of(const uint8_t* out, int32_t n) {
  if(n < 4 || out[0] != 0x88) return -1;
  return out[2] << 8 | out[3];
}

static void test_data_socket(void) {
  static uint8_t out[4096];
  static uint8_t record[40000];
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_data_init(&g_api_data);
  sc_api_config api = make_config(30000);
  /* two pings (8 s) outlast the hello's 5 s */
  api.ping_ms = 4000;
  g_now_ms = 5000;
  sc_api_init(&g_api, &api);

  /* a bare hello: refused 4401 (a token not the controller's: 4403);
   * the page's close then ends it */
  sc_api_socket* a = sc_api_socket_open(&g_api);
  CHECK(a != NULL);
  CHECK(sc_api_socket_pull(a, out, sizeof out) == 0);
  say_text(a, "hello");
  int32_t n = sc_api_socket_pull(a, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_NO_TOKEN);
  CHECK(sc_api_socket_pull(a, out, sizeof out) == 0);
  uint8_t frame[160];
  size_t length = client_frame(0x8, "\x03\xe8", 2, frame);
  sc_api_socket_received(a, frame, length);
  CHECK(sc_api_socket_pull(a, out, sizeof out) == -1);
  sc_api_socket_end(a);

  /* claimed, a task with one record of 40000 bytes in the ring */
  route("POST", "/api/session", "", "", false);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  route("POST", "/api/tasks", token, TASK_JSON, false);
  CHECK(code() == 202);
  for(size_t i = 0; i < sizeof record; i++) record[i] = (uint8_t)i;
  CHECK(sc_data_begin(&g_api_data, 1, NULL) == 0);
  CHECK(sc_data_push(&g_api_data, 1, SC_DATA_HEADER, record, sizeof record,
                     NULL) == 0);

  /* greeted and opened: the record's frame a part a pull, its head
   * first (126: a 16-bit length) */
  sc_api_socket* b = sc_api_socket_open(&g_api);
  char hello[64];
  snprintf(hello, sizeof hello, "hello %s", token);
  say_text(b, hello);
  CHECK(b->has_hello);
  say_text(b, "open 1 0");
  size_t total = 0;
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(n == (int32_t)sizeof out && out[0] == 0x82 && out[1] == 126);
  size_t wire = (size_t)(out[2] << 8 | out[3]);
  CHECK(wire > sizeof record);
  total = (size_t)n - 4;
  /* a ping from the page meanwhile: its pong waits for the frame */
  length = client_frame(0x9, "p", 1, frame);
  sc_api_socket_received(b, frame, length);
  while(total < wire) {
    n = sc_api_socket_pull(b, out, sizeof out);
    CHECK(n > 0 && out[0] != 0x8a);
    total += (size_t)n;
  }
  CHECK(total == wire);
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(n == 3 && out[0] == 0x8a && out[1] == 1 && out[2] == 'p');
  CHECK(sc_api_socket_pull(b, out, sizeof out) == 0);
  /* acked: freed */
  say_text(b, "ack 1 1");
  CHECK(sc_api_socket_pull(b, out, sizeof out) == 0);
  /* a ping every ping_ms */
  g_now_ms += api.ping_ms;
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(n == 2 && out[0] == 0x89 && out[1] == 0);
  /* bad words: 4400 */
  say_text(b, "open x");

  /* a newer socket's hello takes over: the older closed 4000 at once */
  sc_api_socket* c = sc_api_socket_open(&g_api);
  CHECK(c != NULL);
  sc_api_socket* d = sc_api_socket_open(&g_api);
  CHECK(d != NULL);
  sc_api_socket* e = sc_api_socket_open(&g_api);
  /* two not yet greeted (c, d): a third refused */
  CHECK(e == NULL);
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_BAD);
  say_text(c, hello);
  CHECK(c->has_hello);
  /* b closed already; its linger runs out */
  g_now_ms += SC_API_SOCKET_LINGER_MS;
  CHECK(sc_api_socket_pull(b, out, sizeof out) == -1);
  sc_api_socket_end(b);
  sc_api_socket* f = sc_api_socket_open(&g_api);
  CHECK(f != NULL);
  say_text(f, hello);
  n = sc_api_socket_pull(c, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_REPLACED);
  CHECK(f->has_hello);

  /* no hello within SC_API_SOCKET_HELLO_MS: 4401 */
  g_now_ms += SC_API_SOCKET_HELLO_MS;
  sc_api_socket_received(f, frame, 0);
  n = sc_api_socket_pull(d, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_NO_TOKEN);
  /* nothing heard for two pings: done, no close frame */
  g_now_ms += 2 * api.ping_ms;
  CHECK(sc_api_socket_pull(f, out, sizeof out) == -1);
  sc_api_socket_end(c);
  sc_api_socket_end(d);
  sc_api_socket_end(f);
  CHECK(g_api.caps.held[SC_CAPS_DATA_SOCKET] == 0 &&
        g_api.caps.held[SC_CAPS_DATA_PENDING] == 0);
  sc_data_destroy(&g_api_data);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

int main(void) {
  test_fixed();
  test_pieces();
  test_chunked();
  test_memory();
  test_stream();
  test_snapshot();
  test_routes();
  test_event_stream();
  test_data_socket();
  return TEST_DONE();
}
