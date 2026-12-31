/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_api.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_scanner_mark.h"
#include "sancho.h"
#include "sc_api_holders.h"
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

#define SEGMENTS_MAX 8
#define PATH_MAX_BYTES 512

static const char* const FOCUSMAP_STATE_BY_ORIGIN[] = {"missing", "loaded",
                                                       "corrupt"};

static uint32_t now_ms(const sc_api* api) {
  return api->config.platform->now_ms(api->config.platform->context);
}

static void log_and_publish_line(sc_api* api, const char* line) {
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
  sc_session_init(&api->session, config->controller_alive_ms);
  sc_caps_init(&api->caps);
  publish_session(api);
}

uint32_t sc_api_alive_ms(const sc_api* api) {
  return api->config.controller_alive_ms;
}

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

static void note_the_controllers_work(sc_api* api, bool has_job) {
  bool is_working =
    has_job || sc_data_has_unread_records(api->config.data_ring);
  sc_session_note_work(&api->session, now_ms(api), is_working);
}

void sc_api_run_watchdog(sc_api* api) {
  bool has_job = sc_queue_has_job(api->config.queue);
  note_the_controllers_work(api, has_job);
  if(sc_session_check_gone(&api->session, now_ms(api), has_job)) {
    sc_queue_end_job(api->config.queue);
    log_and_publish_line(api, "the controller is gone: the job ends");
  }
  if(api->config.on_no_page_alive_or_null != NULL &&
     sc_session_is_alive(&api->session, now_ms(api)) == false) {
    api->config.on_no_page_alive_or_null(api->config.no_page_alive_context);
  }
}

static void session_claim(sc_api* api, const sc_api_request* request,
                          sc_api_reply* reply) {
  char force[8];
  uint8_t bytes[SC_TOKEN_BYTES];
  char token[SC_TOKEN_TEXT];
  bool is_force =
    sc_http_param(request->raw_query, "force", force, sizeof force) == 0 &&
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
  note_the_controllers_work(api, has_job);
  sc_claim_result result = sc_session_claim(
    &api->session, now_ms(api), has_job, is_force,
    request->token[0] != 0 ? request->token : NULL, bytes, token);
  bool is_granted =
    result == SC_CLAIM_GRANTED || result == SC_CLAIM_END_JOB_THEN_GRANTED;
  if(result == SC_CLAIM_END_JOB_THEN_GRANTED) {
    sc_queue_end_job(api->config.queue);
    log_and_publish_line(api, "control taken over: the job ends");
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

static void session_say_unfinished_work(sc_api* api,
                                        const sc_api_request* request,
                                        sc_api_reply* reply) {
  char unfinished[4];
  if(sc_http_param(request->raw_query, "unfinished", unfinished,
                   sizeof unfinished) != 0 ||
     (strcmp(unfinished, "0") != 0 && strcmp(unfinished, "1") != 0)) {
    sc_api_reply_error(reply, 422, "PUT /api/session?unfinished=0 or 1 only");
    return;
  }
  sc_session_say_unfinished_work(&api->session, strcmp(unfinished, "1") == 0);
  sc_api_reply_json(reply, 200, "{\"ok\":true}");
}

static uint32_t parse_task_id_or_zero(const char* text) {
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
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id = SC_NO_TASK;
  if(sc_body_parse_task(request->body, request->body_length,
                        &api->posted_task_parsed_off_the_stack, reason) != 0) {
    sc_api_reply_error(reply, 422, reason);
    return;
  }
  switch(sc_queue_add(api->config.queue, &api->posted_task_parsed_off_the_stack,
                      &id, reason)) {
    case SC_ADD_QUEUED:
      sc_api_reply_json(reply, 202, "{\"id\":%" PRIu32 "}", id);
      break;
    case SC_ADD_MALFORMED_FIELD:
    case SC_ADD_UNSAFE_WINDOW:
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
  char reason[SC_REASON_TEXT_BYTES];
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
    case SC_ANSWER_NO_SUCH_TASK:
      sc_api_reply_error(reply, 404, "no such task");
      break;
    case SC_ANSWER_NOT_WAITING:
      sc_api_reply_error(reply, 409, "not waiting");
      break;
    case SC_ANSWER_MALFORMED:
      sc_api_reply_error(reply, 422, "focus: an offset or 1..8 offsets");
      break;
    case SC_ANSWER_TOO_MANY_CROPS:
      sc_api_reply_error(reply, 422, "focus: more than 12 crops in all");
      break;
    case SC_ANSWER_UNSAFE_OFFSET:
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
    case SC_DELETE_NO_SUCH_TASK:
      sc_api_reply_error(reply, 404, "no such task");
      break;
  }
}

typedef struct method {
  bool is_get, is_post, is_put, is_delete;
} method;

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
    if(sc_http_param(request->raw_query, "state", state, sizeof state) ||
       strcmp(state, "queued") != 0) {
      sc_api_reply_error(reply, 422, "DELETE /api/tasks?state=queued only");
      return SC_API_REPLIED;
    }
    sc_api_reply_json(reply, 200, "{\"dropped\":%" PRIu32 "}",
                      sc_queue_clear_queued(api->config.queue));
    return SC_API_REPLIED;
  }
  if(n == 3 && strcmp(seg[2], "events") == 0 && m.is_get) return SC_API_EVENTS;
  uint32_t id = n >= 3 ? parse_task_id_or_zero(seg[2]) : 0;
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

static bool names_its_scanner_through_the_scan_server(const char* name) {
  return strcmp(name, "focus.txt") == 0 || strcmp(name, "dmax.txt") == 0;
}

static int32_t store_file(sc_api* api, const char* name,
                          const sc_api_request* request) {
  const sc_api_config* config = &api->config;
  if(names_its_scanner_through_the_scan_server(name) &&
     config->store_for_the_connected_scanner_or_null != NULL) {
    return config->store_for_the_connected_scanner_or_null(
      config->check_context, name, request->body, request->body_length);
  }
  return config->platform->store_write_atomically(
    config->platform->context, name, request->body, request->body_length);
}

static bool is_stored_for_another_scanner(sc_api* api, const char* name) {
  const sc_platform* platform = api->config.platform;
  char connected[SC_SCANNER_ID_LENGTH + 1];
  char owner[FT_SCANNER_ID_BYTES + 1];
  if(names_its_scanner_through_the_scan_server(name) == false ||
     sc_copy_kept_scanner_id(connected) == false) {
    return false;
  }
  size_t length = 0;
  const char* text =
    platform->borrow_record_or_null(platform->context, name, &length);
  ft_find_scanner_mark(text, text != NULL ? length : 0, owner);
  if(text != NULL && platform->give_back_record_or_null != NULL) {
    platform->give_back_record_or_null(platform->context, text);
  }
  if(sc_is_another_scanner_connected(owner, connected) == false) return false;
  char line[128];
  snprintf(line, sizeof line, SC_OF_ANOTHER_SCANNER_FORMAT, name, owner,
           connected);
  platform->log(platform->context, line);
  return true;
}

static void check_and_store_file(sc_api* api, const char* name,
                                 const sc_api_request* request,
                                 sc_api_reply* reply) {
  char reason[SC_API_REASON_MAX];
  if(api->config.check_file(api->config.check_context, name, request->body,
                            request->body_length, reason) != 0) {
    sc_api_reply_error(reply, 422, reason);
    return;
  }
  if(store_file(api, name, request) != 0) {
    char message[64];
    snprintf(message, sizeof message, "cannot write %s", name);
    sc_api_reply_error(reply, 500, message);
    return;
  }
  if(api->config.after_storing_file_or_null != NULL)
    api->config.after_storing_file_or_null(api->config.check_context, name);
  sc_api_reply_json(reply, 200, "{\"ok\":true}");
}

static bool route_scanner_file(sc_api* api, const sc_api_request* request,
                               const char* name, method m,
                               sc_api_reply* reply) {
  if(m.is_get && is_stored_for_another_scanner(api, name)) {
    sc_api_reply_error(reply, 404, "no such file");
    return true;
  }
  if(m.is_get) {
    api->config.platform->reply_record_no_store_or_404(
      api->config.platform->context, reply, name);
    return true;
  }
  if(m.is_put == false) return false;
  check_and_store_file(api, name, request, reply);
  return true;
}

static bool route_dark_levels(sc_api* api, const sc_api_request* request,
                              method m, sc_api_reply* reply) {
  if(m.is_put && sc_queue_has_job(api->config.queue)) {
    sc_api_reply_error(reply, 409, "a scan runs: send them after it");
    return true;
  }
  return route_scanner_file(api, request, SC_API_DARK_LEVELS_NAME, m, reply);
}

typedef struct focusmap_text {
  sc_focusmap* focusmap;
  uint32_t next;
  bool is_header_only;
} focusmap_text;

static int32_t next_focusmap_piece(void* state, char* out, size_t capacity) {
  focusmap_text* text = state;
  if(capacity < SC_FOCUSMAP_PIECE_MAX) return -1;
  if(text->is_header_only && text->next > 0) return 0;
  return sc_api_pulled_length_or_failed(
    sc_focusmap_text_piece(text->focusmap, &text->next, out));
}

static bool is_focusmap_of_another_scanner(sc_focusmap* focusmap) {
  char owner[FT_SCANNER_ID_BYTES + 1];
  char connected[SC_SCANNER_ID_LENGTH + 1];
  sc_focusmap_copy_scanner_id(focusmap, owner);
  return sc_is_another_scanner_connected(owner, connected);
}

static bool is_store_asked(const sc_api_request* request) {
  char store[4];
  return sc_http_param(request->raw_query, "store", store, sizeof store) == 0 &&
         strcmp(store, "1") == 0;
}

static void route_focusmap(sc_api* api, const sc_api_request* request, int n,
                           char** seg, method m, sc_api_reply* reply) {
  sc_focusmap* focusmap = api->config.focusmap;
  if(n == 2 && m.is_get) {
    focusmap_text* text = sc_api_reply_state(reply, sizeof *text);
    text->focusmap = focusmap;
    text->next = 0;
    text->is_header_only = is_focusmap_of_another_scanner(focusmap);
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
        if(is_store_asked(request) == true &&
           api->config.store_the_focus_map_now() != 0) {
          sc_api_reply_error(
            reply, 500,
            "the focus map is merged but not stored (the store failed)");
          break;
        }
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
  if(n == 2 && m.is_delete) {
    if(sc_focusmap_empty_and_store(focusmap) != 0) {
      sc_api_reply_error(
        reply, 500, "the focus map is empty but not stored (the store failed)");
      return;
    }
    sc_api_reply_json(reply, 200, "{\"ok\":true}");
    return;
  }
  if(n == 3 && strcmp(seg[2], "status") == 0 && m.is_get) {
    sc_focusmap_status status = sc_focusmap_get_status(focusmap);
    sc_api_reply_json(reply, 200,
                      "{\"state\":\"%s\",\"records\":%u,\"dirty\":%s,"
                      "\"store_failed\":%s}",
                      FOCUSMAP_STATE_BY_ORIGIN[status.origin],
                      (unsigned)status.holder_bucket_records,
                      status.is_dirty ? "true" : "false",
                      status.is_store_failed ? "true" : "false");
    return;
  }
  sc_api_reply_error(reply, 404, "not found");
}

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

static int split_path_into_segments(const char* path, char* copy,
                                    size_t copy_capacity, char** segments,
                                    int segments_max) {
  int n = 0;
  snprintf(copy, copy_capacity, "%s", path);
  for(char* p = copy; *p;) {
    if(*p == '/') {
      *p++ = 0;
      continue;
    }
    if(n == segments_max) return -1;
    segments[n++] = p;
    while(*p && *p != '/') p++;
  }
  return n;
}

static bool is_page_file_path(int n, char** seg) {
  return n <= 1 && (n == 0 || sc_is_name_ok(seg[0]));
}

static bool is_viewer_route(int n, char** seg, method m) {
  if(n <= 1) return true;
  if(n == 2 &&
     m.is_get &&
     (strcmp(seg[1], "status") == 0 ||
      strcmp(seg[1], "tasks") == 0 ||
      strcmp(seg[1], "ledger") == 0 ||
      strcmp(seg[1], "data") == 0 ||
      strcmp(seg[1], "holders") == 0 ||
      strcmp(seg[1], SC_API_WEDGE_RECORD_NAME) == 0))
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
  int n = split_path_into_segments(request->decoded_path, copy, sizeof copy,
                                   seg, SEGMENTS_MAX);
  method m = {strcmp(request->method, "GET") == 0,
              strcmp(request->method, "POST") == 0,
              strcmp(request->method, "PUT") == 0,
              strcmp(request->method, "DELETE") == 0};
  if(n < 0) {
    sc_api_reply_error(reply, 404, "not found");
    return SC_API_REPLIED;
  }
  if(is_page_file_path(n, seg)) {
    if(m.is_get) {
      api->config.platform->reply_page_or_404(api->config.platform->context,
                                              reply, n ? seg[0] : "index.html",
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
  if(n == 2 &&
     strcmp(name, "session") == 0 &&
     (m.is_post || m.is_put || m.is_delete)) {
    if(m.is_post) {
      session_claim(api, request, reply);
    } else if(m.is_put) {
      session_say_unfinished_work(api, request, reply);
    } else {
      session_release(api, request, reply);
    }
    return SC_API_REPLIED;
  }
  if(n == 2 &&
     (strcmp(name, "focus.txt") == 0 ||
      strcmp(name, "dmax.txt") == 0 ||
      strcmp(name, "faulty.txt") == 0) &&
     route_scanner_file(api, request, name, m, reply)) {
    return SC_API_REPLIED;
  }
  if(n == 2 &&
     strcmp(name, SC_API_DARK_LEVELS_NAME) == 0 &&
     route_dark_levels(api, request, m, reply)) {
    return SC_API_REPLIED;
  }
  if(n == 2 && strcmp(name, SC_API_WEDGE_RECORD_NAME) == 0 && m.is_get) {
    api->config.platform->reply_record_no_store_or_404(
      api->config.platform->context, reply, SC_API_WEDGE_RECORD_NAME);
    return SC_API_REPLIED;
  }
  if(n == 2 && strcmp(name, "status") == 0 && m.is_get) {
    char scanner_id[SC_SCANNER_ID_LENGTH + 1];
    if(sc_copy_kept_scanner_id(scanner_id)) {
      sc_api_reply_json(reply, 200,
                        "{\"version\":\"%s\",\"scanner_id\":\"%s\"}",
                        api->config.version, scanner_id);
    } else {
      sc_api_reply_json(reply, 200, "{\"version\":\"%s\"}",
                        api->config.version);
    }
    return SC_API_REPLIED;
  }
  if(strcmp(name, "focusmap") == 0) {
    route_focusmap(api, request, n, seg, m, reply);
    return SC_API_REPLIED;
  }
  if(n == 2 && strcmp(name, "holders") == 0 && m.is_get) {
    sc_api_reply_holders(reply);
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

static const char KEEPALIVE[] = ": keepalive\n\n";
#define KEEPALIVE_LENGTH (sizeof KEEPALIVE - 1)

static const char EVENT_END[] = "\n\n";
#define EVENT_END_LENGTH (sizeof EVENT_END - 1)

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
        memcpy(out + length, EVENT_END, EVENT_END_LENGTH);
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
  uint32_t heartbeat_ms =
    api->config.controller_alive_ms / SC_API_HEARTBEATS_PER_ALIVE;
  if(length == 0 && now - stream->last_sent_ms >= heartbeat_ms) {
    memcpy(out, KEEPALIVE, KEEPALIVE_LENGTH);
    length = KEEPALIVE_LENGTH;
  }
  if(length > 0) stream->last_sent_ms = now;
  return sc_api_pulled_length_or_failed(length);
}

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
  if(sc_http_param(request->raw_query, "since", since_text,
                   sizeof since_text) == 0) {
    since = strtoull(since_text, NULL, 10);
  }
  if(request->last_event_id[0] != 0) {
    since = strtoull(request->last_event_id, NULL, 10);
  }
  bool is_controller = sc_api_touch(api, request->token) == SC_API_CONTROLLER;
  sc_caps_kind kind =
    is_controller ? SC_CAPS_CONTROLLER_EVENTS : SC_CAPS_VIEWER_EVENTS;
  sc_api_events* stream = NULL;
  for(uint32_t index = 0; index < SC_API_EVENT_STREAMS; index++) {
    if(api->streams[index].is_used == false) stream = &api->streams[index];
  }
  sc_caps_slot slot;
  bool is_first_try = waited_ms == 0;
  bool is_taken = sc_caps_take(&api->caps, kind, is_first_try, &slot);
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
  stream->last_sent_ms = now_ms(api);
  sc_api_reply_stream(reply, 200, "text/event-stream", NO_STORE, next_events,
                      end_events, stream);
  return true;
}

enum { SNAPSHOT_HEAD_NEXT, SNAPSHOT_TASKS_NEXT, SNAPSHOT_DONE };

typedef char snapshot_fits_in_reply_state
  [sizeof(sc_api_snapshot) <= SC_API_STATE_MAX ? 1 : -1];

void sc_api_begin_snapshot(sc_api_snapshot* snapshot, sc_queue* queue,
                           uint64_t revision, uint32_t boot) {
  snapshot->queue = queue;
  snapshot->revision = revision;
  snapshot->boot = boot;
  snapshot->last_task_id_written = 0;
  snapshot->stage = SNAPSHOT_HEAD_NEXT;
}

int32_t sc_api_next_snapshot(void* snapshot_state, char* out, size_t capacity) {
  sc_api_snapshot* snapshot = snapshot_state;
  sc_task_status task;
  sc_queue_status status;
  if(capacity < SC_BODY_SNAPSHOT_PIECE_MAX) return -1;
  switch(snapshot->stage) {
    case SNAPSHOT_HEAD_NEXT:
      snapshot->stage = SNAPSHOT_TASKS_NEXT;
      sc_queue_status_after(snapshot->queue, UINT32_MAX, NULL, &status);
      return sc_body_write_snapshot_head(snapshot->revision, snapshot->boot,
                                         status.is_park_failed, out);
    case SNAPSHOT_TASKS_NEXT: {
      bool is_first = snapshot->last_task_id_written == 0;
      if(sc_queue_status_after(snapshot->queue, snapshot->last_task_id_written,
                               &task, NULL)) {
        snapshot->last_task_id_written = task.id;
        return sc_body_write_snapshot_task(&task, is_first, out);
      }
      snapshot->stage = SNAPSHOT_DONE;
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
