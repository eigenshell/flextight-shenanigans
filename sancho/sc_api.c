/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_api.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_api_reply.h"
#include "sc_body.h"
#include "sc_caps.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_http.h"
#include "sc_ledger.h"
#include "sc_queue.h"
#include "sc_session.h"
#include "sc_task.h"

static const char JSON[] = "application/json";
static const char NO_STORE[] = "no-store";
static const char TEXT[] = "text/plain; charset=utf-8";

/* a path's segments at most; a path's copy at its longest */
#define SEGMENTS_MAX 8
#define PATH_MAX_BYTES 512

/* the focus map's states, as sc_focusmap_origin numbers them */
static const char* const FOCUSMAP_STATES[] = {"missing", "loaded", "corrupt"};

/* --- the session */

static uint32_t now_ms(const sc_api* api) {
  return api->config.platform->now_ms(api->config.platform->context);
}

/* a line of Sancho's own: the log and a line event of no task */
static void say(sc_api* api, const char* line) {
  api->config.platform->log(api->config.platform->context, line);
  sc_events_line(api->config.events, 0, line);
}

static void publish_session(sc_api* api) {
  sc_events_session(api->config.events, api->session.has_controller,
                    api->epoch);
}

void sc_api_init(sc_api* api, const sc_api_config* config) {
  memset(api, 0, sizeof *api);
  api->config = *config;
  sc_session_init(&api->session, config->alive_ms);
  sc_caps_init(&api->caps);
  publish_session(api);
}

uint32_t sc_api_alive_ms(const sc_api* api) { return api->config.alive_ms; }

sc_api_check sc_api_touch(sc_api* api, const char* token) {
  if(token[0] == 0) return SC_API_NO_TOKEN;
  return sc_session_touch(&api->session, token, now_ms(api))
           ? SC_API_CONTROLLER
           : SC_API_WRONG_TOKEN;
}

bool sc_api_stream_opened(sc_api* api, const char* token) {
  if(token[0] == 0) return false;
  bool is_controller = sc_session_touch(&api->session, token, now_ms(api));
  if(is_controller) {
    sc_session_stream_opened(&api->session, token, now_ms(api));
  }
  return is_controller;
}

void sc_api_stream_closed(sc_api* api, const char* token) {
  if(token[0] == 0) return;
  sc_session_stream_closed(&api->session, token, now_ms(api));
}

void sc_api_tick(sc_api* api) {
  bool has_job = sc_queue_has_job(api->config.queue);
  if(sc_session_check_gone(&api->session, now_ms(api), has_job)) {
    sc_queue_end_job(api->config.queue);
    say(api, "sancho: the controller is gone: the job ends");
  }
  /* no page to save the data: it goes (a refresh within alive_ms
   * resumes) */
  if(api->config.gone != NULL &&
     sc_session_is_alive(&api->session, now_ms(api)) == false) {
    api->config.gone(api->config.gone_context);
  }
}

static void session_claim(sc_api* api, const sc_api_request* request,
                          sc_api_reply* reply) {
  char force[8];
  uint8_t bytes[SC_TOKEN_BYTES];
  char token[SC_TOKEN_TEXT];
  bool is_force =
    sc_http_param(request->query, "force", force, sizeof force) == 0 &&
    strcmp(force, "1") == 0;
  if(api->config.platform->random(api->config.platform->context, bytes,
                                  sizeof bytes) != 0) {
    sc_api_reply_error(reply, 500, "no random bytes for a token");
    return;
  }
  char before[SC_TOKEN_TEXT];
  memcpy(before, api->session.token, sizeof before);
  bool had_controller = api->session.has_controller;
  bool has_job = sc_queue_has_job(api->config.queue);
  sc_claim_result result = sc_session_claim(
    &api->session, now_ms(api), has_job, is_force,
    request->token[0] != 0 ? request->token : NULL, bytes, token);
  bool is_granted =
    result == SC_CLAIM_GRANTED || result == SC_CLAIM_END_JOB_THEN_GRANTED;
  if(result == SC_CLAIM_END_JOB_THEN_GRANTED) {
    sc_queue_end_job(api->config.queue);
    say(api, "sancho: control taken over: the job ends");
  }
  if(is_granted && (had_controller == false || strcmp(before, token) != 0)) {
    api->epoch++;
    publish_session(api);
  }
  switch(result) {
    case SC_CLAIM_GRANTED:
    case SC_CLAIM_END_JOB_THEN_GRANTED:
      sc_api_reply_json(reply, 200, "{\"token\":\"%s\",\"epoch\":%" PRIu32 "}",
                        token, api->epoch);
      break;
    case SC_CLAIM_HELD:
      sc_api_reply_error(reply, 409, "held");
      break;
    case SC_CLAIM_BUSY:
      sc_api_reply_error(reply, 409, "busy");
      break;
  }
}

static void session_release(sc_api* api, const sc_api_request* request,
                            sc_api_reply* reply) {
  bool has_job = sc_queue_has_job(api->config.queue);
  switch(sc_session_release(&api->session, request->token, has_job)) {
    case SC_RELEASE_DONE:
      publish_session(api);
      sc_api_reply_json(reply, 200, "{\"ok\":true}");
      break;
    case SC_RELEASE_BUSY:
      sc_api_reply_error(reply, 409, "busy");
      break;
    case SC_RELEASE_NOT_CONTROLLER:
      sc_api_reply_error(reply, 403, "not the controller");
      break;
  }
}

/* --- the tasks */

/* a task id from the path: 1..UINT32_MAX, digits only; 0: not one */
static uint32_t task_id(const char* text) {
  uint64_t id = 0;
  if(*text == 0 || strlen(text) > 10) return 0;
  for(; *text; text++) {
    if(*text < '0' || *text > '9') return 0;
    id = id * 10 + (uint64_t)(*text - '0');
  }
  return id > UINT32_MAX ? 0 : (uint32_t)id;
}

static void task_add(sc_api* api, const sc_api_request* request,
                     sc_api_reply* reply) {
  char reason[SC_REASON_MAX];
  uint32_t id = SC_NO_TASK;
  if(sc_body_parse_task(request->body, request->body_length, &api->task,
                        reason) != 0) {
    sc_api_reply_error(reply, 422, reason);
    return;
  }
  /* the strip is the page's scan label only (sc_queue_add checks it is
   * a name): Sancho keeps no folder for it */
  switch(sc_queue_add(api->config.queue, &api->task, &id, reason)) {
    case SC_ADD_QUEUED:
      sc_api_reply_json(reply, 202, "{\"id\":%" PRIu32 "}", id);
      break;
    case SC_ADD_BAD:
    case SC_ADD_UNSAFE:
      sc_api_reply_error(reply, 422, reason);
      break;
    case SC_ADD_NAME_EXISTS:
      sc_api_reply_error(reply, 409, reason);
      break;
    case SC_ADD_FULL:
      sc_api_reply_error(reply, 507, reason);
      break;
  }
}

static void task_focus(sc_api* api, uint32_t id, const sc_api_request* request,
                       sc_api_reply* reply) {
  char reason[SC_REASON_MAX];
  sc_focus answer;
  if(sc_body_parse_focus(request->body, request->body_length, &answer,
                         reason) != 0) {
    sc_api_reply_error(reply, 422, reason);
    return;
  }
  switch(sc_queue_answer_focus(api->config.queue, id, &answer, reason)) {
    case SC_ANSWER_ACCEPTED:
      sc_api_reply_json(reply, 200, "{\"ok\":true}");
      break;
    case SC_ANSWER_UNKNOWN:
      sc_api_reply_error(reply, 404, "no such task");
      break;
    case SC_ANSWER_NOT_WAITING:
      sc_api_reply_error(reply, 409, "not waiting");
      break;
    case SC_ANSWER_BAD:
      sc_api_reply_error(reply, 422, "focus: an offset or 1..8 offsets");
      break;
    case SC_ANSWER_TOO_MANY_CROPS:
      sc_api_reply_error(reply, 422, "focus: more than 8 crops in all");
      break;
    case SC_ANSWER_UNSAFE:
      sc_api_reply_error(reply, 422, reason);
      break;
  }
}

static void task_delete(sc_api* api, uint32_t id, sc_api_reply* reply) {
  switch(sc_queue_delete(api->config.queue, id)) {
    case SC_DELETE_DROPPED:
      sc_api_reply_json(reply, 200, "{\"ok\":true,\"was\":\"dropped\"}");
      break;
    case SC_DELETE_STOPPING:
      sc_api_reply_json(reply, 200, "{\"ok\":true,\"was\":\"stopping\"}");
      break;
    case SC_DELETE_UNKNOWN:
      sc_api_reply_error(reply, 404, "no such task");
      break;
  }
}

/* the request's method */
typedef struct method {
  bool is_get, is_post, is_put, is_delete;
} method;

/* /api/tasks... */
static sc_api_route_result route_tasks(sc_api* api,
                                       const sc_api_request* request, int n,
                                       char** seg, method m,
                                       sc_api_reply* reply) {
  if(n == 2 && m.is_get) {
    sc_api_reply_snapshot(reply, api->config.queue,
                          sc_events_top(api->config.events),
                          sc_events_boot(api->config.events));
    return SC_API_REPLIED;
  }
  if(n == 2 && m.is_post) {
    task_add(api, request, reply);
    return SC_API_REPLIED;
  }
  if(n == 2 && m.is_delete) {
    char state[16];
    if(sc_http_param(request->query, "state", state, sizeof state) ||
       strcmp(state, "queued") != 0) {
      sc_api_reply_error(reply, 422, "DELETE /api/tasks?state=queued only");
      return SC_API_REPLIED;
    }
    sc_api_reply_json(reply, 200, "{\"dropped\":%" PRIu32 "}",
                      sc_queue_clear_queued(api->config.queue));
    return SC_API_REPLIED;
  }
  if(n == 3 && strcmp(seg[2], "events") == 0 && m.is_get) return SC_API_EVENTS;
  uint32_t id = n >= 3 ? task_id(seg[2]) : 0;
  if(id == 0) {
    sc_api_reply_error(reply, 404, "not found");
  } else if(n == 3 && m.is_delete) {
    task_delete(api, id, reply);
  } else if(n == 4 && strcmp(seg[3], "focus") == 0 && m.is_put) {
    task_focus(api, id, request, reply);
  } else {
    sc_api_reply_error(reply, 404, "not found");
  }
  return SC_API_REPLIED;
}

/* --- the scanner's own files */

/* one of the scanner's own files, checked (config.check_file), then
 * kept (focus.txt is read at the next start) */
static void put_file(sc_api* api, const char* name,
                     const sc_api_request* request, sc_api_reply* reply) {
  char reason[SC_API_REASON_MAX];
  if(api->config.check_file(api->config.check_context, name, request->body,
                            request->body_length, reason) != 0) {
    sc_api_reply_error(reply, 422, reason);
    return;
  }
  if(api->config.platform->store_write(api->config.platform->context, name,
                                       request->body,
                                       request->body_length) != 0) {
    char message[64];
    snprintf(message, sizeof message, "cannot write %s", name);
    sc_api_reply_error(reply, 500, message);
    return;
  }
  sc_api_reply_json(reply, 200, "{\"ok\":true}");
}

/* /api/<name> of one of the scanner's own files: GET it, PUT it checked;
 * false: another method */
static bool route_file(sc_api* api, const sc_api_request* request,
                       const char* name, method m, sc_api_reply* reply) {
  if(m.is_get) {
    api->config.platform->reply_record(api->config.platform->context, reply,
                                       name);
    return true;
  }
  if(m.is_put == false) return false;
  put_file(api, name, request, reply);
  return true;
}

/* the focus map's text: a piece of it at a time */
typedef struct focusmap_text {
  sc_focusmap* focusmap;
  uint32_t next;
} focusmap_text;

static int32_t next_focusmap_piece(void* state, char* out, size_t capacity) {
  focusmap_text* text = state;
  if(capacity < SC_FOCUSMAP_PIECE_MAX) return -1;
  /* safe: a piece is under SC_FOCUSMAP_PIECE_MAX */
  return (int32_t)sc_focusmap_text_piece(text->focusmap, &text->next, out);
}

/* /api/focusmap: GET its text (chunked: never whole in RAM), PUT lines
 * merged in, GET .../status */
static void route_focusmap(sc_api* api, const sc_api_request* request, int n,
                           char** seg, method m, sc_api_reply* reply) {
  sc_focusmap* focusmap = api->config.focusmap;
  if(n == 2 && m.is_get) {
    focusmap_text* text = sc_api_reply_state(reply, sizeof *text);
    text->focusmap = focusmap;
    text->next = 0;
    sc_api_reply_pieces(reply, 200, TEXT, NO_STORE, SC_HTTP_NO_LENGTH,
                        next_focusmap_piece, NULL, text);
    return;
  }
  if(n == 2 && m.is_put) {
    char reason[SC_FOCUSMAP_REASON_MAX];
    uint32_t changed = 0;
    switch(sc_focusmap_merge(focusmap, request->body, request->body_length,
                             &changed, reason)) {
      case FT_FOCUSMAP_OK:
        sc_api_reply_json(reply, 200, "{\"ok\":true,\"changed\":%u}",
                          (unsigned)changed);
        break;
      case FT_FOCUSMAP_BAD:
        sc_api_reply_error(reply, 400, reason);
        break;
      case FT_FOCUSMAP_FULL:
        sc_api_reply_error(reply, 507, reason);
        break;
    }
    return;
  }
  if(n == 3 && strcmp(seg[2], "status") == 0 && m.is_get) {
    sc_focusmap_status status = sc_focusmap_get_status(focusmap);
    sc_api_reply_json(reply, 200,
                      "{\"state\":\"%s\",\"records\":%u,\"dirty\":%s,"
                      "\"store_failed\":%s}",
                      FOCUSMAP_STATES[status.origin], (unsigned)status.records,
                      status.is_dirty ? "true" : "false",
                      status.is_store_failed ? "true" : "false");
    return;
  }
  sc_api_reply_error(reply, 404, "not found");
}

/* GET /api/ledger: the last ended tasks (sc_ledger.h) as JSON */
static void get_ledger(sc_api* api, sc_api_reply* reply) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  char text[SC_BODY_LEDGER_MAX];
  uint32_t count = sc_ledger_read(api->config.ledger, records);
  int32_t length = sc_body_write_ledger(records, count, text, sizeof text);
  if(length < 0) {
    sc_api_reply_error(reply, 500, "ledger too long");
    return;
  }
  sc_api_reply_bytes(reply, 200, JSON, NO_STORE, text, (size_t)length);
}

/* --- the routes */

/* path split on '/' (empty segments skipped): seg[0..n) point into
 * copy; -1 past max */
static int split(const char* path, char* copy, size_t capacity, char** seg,
                 int max) {
  int n = 0;
  snprintf(copy, capacity, "%s", path);
  for(char* p = copy; *p;) {
    if(*p == '/') {
      *p++ = 0;
      continue;
    }
    if(n == max) return -1;
    seg[n++] = p;
    while(*p && *p != '/') p++;
  }
  return n;
}

/* The routes a viewer (no token) may use. */
static bool is_viewer_route(int n, char** seg, method m) {
  if(n <= 1) return true;
  /* /api/data: the data socket's hello carries the token */
  if(n == 2 &&
     m.is_get &&
     (strcmp(seg[1], "status") == 0 ||
      strcmp(seg[1], "tasks") == 0 ||
      strcmp(seg[1], "ledger") == 0 ||
      strcmp(seg[1], "data") == 0))
    return true;
  if(n == 3 &&
     m.is_get &&
     strcmp(seg[1], "tasks") == 0 &&
     strcmp(seg[2], "events") == 0)
    return true;
  return n == 2 && m.is_post && strcmp(seg[1], "session") == 0;
}

sc_api_route_result sc_api_route(sc_api* api, const sc_api_request* request,
                                 sc_api_reply* reply) {
  char copy[PATH_MAX_BYTES], *seg[SEGMENTS_MAX];
  int n = split(request->path, copy, sizeof copy, seg, SEGMENTS_MAX);
  method m = {strcmp(request->method, "GET") == 0,
              strcmp(request->method, "POST") == 0,
              strcmp(request->method, "PUT") == 0,
              strcmp(request->method, "DELETE") == 0};
  if(n < 0) {
    sc_api_reply_error(reply, 404, "not found");
    return SC_API_REPLIED;
  }
  /* the page's files */
  if(n <= 1 && (n == 0 || sc_is_name_ok(seg[0]))) {
    if(m.is_get) {
      api->config.platform->reply_page(api->config.platform->context, reply,
                                       n ? seg[0] : "index.html",
                                       request->if_none_match);
    } else {
      sc_api_reply_error(reply, 405, "GET only");
    }
    return SC_API_REPLIED;
  }
  if(n < 2 || strcmp(seg[0], "api") != 0) {
    sc_api_reply_error(reply, 404, "not found");
    return SC_API_REPLIED;
  }
  /* any request with the controller's token keeps it alive; the rest
   * of the routes need it */
  sc_api_check check = sc_api_touch(api, request->token);
  if(is_viewer_route(n, seg, m) == false) {
    switch(check) {
      case SC_API_CONTROLLER:
        break;
      case SC_API_NO_TOKEN:
        sc_api_reply_error(reply, 401, "no token: claim the session first");
        return SC_API_REPLIED;
      case SC_API_WRONG_TOKEN:
        sc_api_reply_error(reply, 403, "not the controller");
        return SC_API_REPLIED;
    }
  }
  const char* name = seg[1];
  if(n == 2 && strcmp(name, "data") == 0 && m.is_get) {
    if(request->is_websocket) return SC_API_DATA;
    sc_api_reply_error(reply, 400,
                       "/api/data is a WebSocket (Upgrade: websocket)");
    return SC_API_REPLIED;
  }
  if(n == 2 && strcmp(name, "session") == 0 && (m.is_post || m.is_delete)) {
    if(m.is_post) {
      session_claim(api, request, reply);
    } else {
      session_release(api, request, reply);
    }
    return SC_API_REPLIED;
  }
  if(n == 2 &&
     (strcmp(name, "focus.txt") == 0 || strcmp(name, "dmax.txt") == 0) &&
     route_file(api, request, name, m, reply)) {
    return SC_API_REPLIED;
  }
  if(n == 2 && strcmp(name, "status") == 0 && m.is_get) {
    sc_api_reply_json(reply, 200, "{\"version\":\"%s\"}", api->config.version);
    return SC_API_REPLIED;
  }
  if(strcmp(name, "focusmap") == 0) {
    route_focusmap(api, request, n, seg, m, reply);
    return SC_API_REPLIED;
  }
  if(n == 2 && strcmp(name, "ledger") == 0 && m.is_get) {
    get_ledger(api, reply);
    return SC_API_REPLIED;
  }
  if(strcmp(name, "tasks") == 0) {
    return route_tasks(api, request, n, seg, m, reply);
  }
  sc_api_reply_error(reply, 404, "not found");
  return SC_API_REPLIED;
}

/* --- the event stream */

static const char KEEPALIVE[] = ": keepalive\n\n";
#define KEEPALIVE_LENGTH (sizeof KEEPALIVE - 1)

/* "\n\n": a queue event's end */
#define EVENT_END_LENGTH 2

/* The stream's next bytes: the events ready (a queue event's snapshot a
 * piece at a time, then its end), else the keep-alive comment when one
 * is due. -1: a newer controller stream took the slot, or the events
 * stopped. */
static int32_t next_events(void* state, char* out, size_t capacity) {
  sc_api_events* stream = state;
  sc_api* api = stream->api;
  sc_events* events = api->config.events;
  size_t length = 0;
  if(sc_caps_is_current(&api->caps, &stream->slot) == false) return -1;
  for(;;) {
    while(stream->is_in_queue_event &&
          capacity - length >= SC_BODY_SNAPSHOT_PIECE_MAX + EVENT_END_LENGTH) {
      int32_t n = sc_api_next_snapshot(&stream->snapshot, out + length,
                                       capacity - length - EVENT_END_LENGTH);
      if(n < 0) return -1;
      if(n == 0) {
        memcpy(out + length, "\n\n", EVENT_END_LENGTH);
        length += EVENT_END_LENGTH;
        stream->is_in_queue_event = false;
      } else {
        length += (size_t)n;
      }
    }
    if(stream->is_in_queue_event || capacity - length < SC_EVENTS_TEXT_MAX)
      break;
    sc_event_kind kind;
    uint64_t number;
    int32_t n =
      sc_events_next(events, &stream->cursor, out + length, 0, &kind, &number);
    if(n < 0) return -1;
    if(n == 0) break;
    length += (size_t)n;
    if(kind == SC_EVENT_QUEUE) {
      sc_api_begin_snapshot(&stream->snapshot, api->config.queue, number,
                            sc_events_boot(events));
      stream->is_in_queue_event = true;
    }
  }
  uint32_t now = now_ms(api);
  uint32_t heartbeat_ms = api->config.alive_ms / SC_API_HEARTBEATS_PER_ALIVE;
  if(length == 0 && now - stream->sent_ms >= heartbeat_ms) {
    memcpy(out, KEEPALIVE, KEEPALIVE_LENGTH);
    length = KEEPALIVE_LENGTH;
  }
  if(length > 0) stream->sent_ms = now;
  /* safe: length <= capacity, which a pull keeps far below 2 GB */
  return (int32_t)length;
}

/* The stream is done: its slot freed, a controller's stream closed. */
static void end_events(void* state) {
  sc_api_events* stream = state;
  sc_api* api = stream->api;
  sc_caps_give(&api->caps, &stream->slot);
  if(stream->is_controller) sc_api_stream_closed(api, stream->token);
  stream->is_used = false;
}

bool sc_api_open_events(sc_api* api, const sc_api_request* request,
                        uint32_t waited_ms, sc_api_reply* reply) {
  char since_text[24];
  uint64_t since = SC_EVENTS_FRESH;
  if(sc_http_param(request->query, "since", since_text, sizeof since_text) ==
     0) {
    since = strtoull(since_text, NULL, 10);
  }
  if(request->last_event_id[0] != 0) {
    since = strtoull(request->last_event_id, NULL, 10);
  }
  /* the controller's stream keeps it alive (a touch decides which kind
   * it is; opened only once it holds a slot) */
  bool is_controller = sc_api_touch(api, request->token) == SC_API_CONTROLLER;
  sc_caps_kind kind =
    is_controller ? SC_CAPS_CONTROLLER_EVENTS : SC_CAPS_VIEWER_EVENTS;
  sc_api_events* stream = NULL;
  for(uint32_t index = 0; index < SC_API_EVENT_STREAMS; index++) {
    if(api->streams[index].is_used == false) stream = &api->streams[index];
  }
  /* asked whatever the streams: a full controller's kind asks its
   * holder to let go at the first try */
  sc_caps_slot slot;
  bool is_taken = sc_caps_take(&api->caps, kind, waited_ms == 0, &slot);
  /* cannot be: the streams are as many as the slots */
  if(is_taken && stream == NULL) {
    sc_caps_give(&api->caps, &slot);
    is_taken = false;
  }
  if(is_taken == false) {
    if(waited_ms < SC_CAPS_TAKE_WAIT_MS) return false;
    sc_api_reply_error(reply, 503,
                       "too many event streams: one controller, two viewers");
    reply->head.is_keep_alive = false;
    return true;
  }
  memset(stream, 0, sizeof *stream);
  stream->is_used = true;
  stream->api = api;
  stream->slot = slot;
  stream->is_controller = is_controller;
  if(is_controller) {
    snprintf(stream->token, sizeof stream->token, "%s", request->token);
    sc_api_stream_opened(api, request->token);
  }
  sc_events_start(api->config.events, &stream->cursor, since);
  stream->sent_ms = now_ms(api);
  sc_api_reply_stream(reply, 200, "text/event-stream", NO_STORE, next_events,
                      end_events, stream);
  return true;
}

/* --- the snapshot */

/* an sc_api_snapshot fits a reply's state */
typedef char
  snapshot_fits[sizeof(sc_api_snapshot) <= SC_API_STATE_MAX ? 1 : -1];

void sc_api_begin_snapshot(sc_api_snapshot* snapshot, sc_queue* queue,
                           uint64_t revision, uint32_t boot) {
  snapshot->queue = queue;
  snapshot->revision = revision;
  snapshot->boot = boot;
  snapshot->after_id = 0;
  snapshot->stage = 0;
}

int32_t sc_api_next_snapshot(void* state, char* out, size_t capacity) {
  sc_api_snapshot* snapshot = state;
  sc_task_status task;
  sc_queue_status status;
  if(capacity < SC_BODY_SNAPSHOT_PIECE_MAX) return -1;
  switch(snapshot->stage) {
    case 0:
      snapshot->stage = 1;
      sc_queue_status_after(snapshot->queue, UINT32_MAX, NULL, &status);
      return sc_body_write_snapshot_head(snapshot->revision, snapshot->boot,
                                         status.is_park_failed, out);
    case 1: {
      bool is_first = snapshot->after_id == 0;
      if(sc_queue_status_after(snapshot->queue, snapshot->after_id, &task,
                               NULL)) {
        snapshot->after_id = task.id;
        return sc_body_write_snapshot_task(&task, is_first, out);
      }
      snapshot->stage = 2;
      return sc_body_write_snapshot_tail(out);
    }
    default:
      return 0;
  }
}

void sc_api_reply_snapshot(sc_api_reply* reply, sc_queue* queue,
                           uint64_t revision, uint32_t boot) {
  sc_api_snapshot* snapshot = sc_api_reply_state(reply, sizeof *snapshot);
  sc_api_begin_snapshot(snapshot, queue, revision, boot);
  sc_api_reply_pieces(reply, 200, JSON, NO_STORE, SC_HTTP_NO_LENGTH,
                      sc_api_next_snapshot, NULL, snapshot);
}
