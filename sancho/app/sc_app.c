/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_app.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"
#include "ft_dark_history.h"
#include "ft_dmax_text.h"
#include "ft_faulty_list.h"
#include "ft_focus.h"
#include "ft_focus_text.h"
#include "ft_focusmap.h"
#include "ft_holder.h"
#include "ft_motor_positions.h"
#include "ft_scanner_mark.h"
#include "sancho.h"
#include "sc_api.h"
#include "sc_conn.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_holders.h"
#include "sc_ledger.h"
#include "sc_microcode.h"
#include "sc_motor_positions.h"
#include "sc_outputs.h"
#include "sc_portal.h"
#include "sc_queue.h"
#include "sc_scanner.h"
#include "sc_tls.h"
#include "sc_ws.h"

#define QUEUE_SCAN_LAMP_LEVEL 255
#define API_WATCHDOG_CHECKS_PER_ALIVE_MIN 10
#define API_WATCHDOG_PERIOD_MAX_MS 1000
#define LOG_LINE_BYTES 256
#define STATUS_LINE_START "status: "
#define LENS_RECORD "focus.txt"
#define LENS_TEXT_OF_MOTOR_POSITIONS_BYTES 2048
#define FAULTY_PIXELS_RECORD "faulty.txt"
#define LIGHT_RECORD "dmax.txt"
#define FOCUSMAP_RECORD "focusmap"
#define HTTPS_SCHEME "https://"
#define NOTHING_DUE_MS UINT32_MAX

typedef struct poll_state {
  bool has_published_the_queue;
  uint64_t published_revision;
  uint32_t newest_task_id;
  bool had_job;
  bool has_run_the_watchdog;
  uint32_t watchdog_ran_ms;
  bool has_status_clock;
  uint32_t status_logged_ms;
  bool has_names_clock;
  uint32_t names_looked_ms;
  uint32_t names_look_period_ms;
} poll_state;

static const sc_app_config* g_config;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_queue g_queue;
static sc_events g_events;
static sc_api g_api;
static sc_conn_config g_conn;
static sc_microcode_config g_microcode;
static sc_scanner_config g_scanner;
static poll_state g_poll;
static sc_server* g_tls_server_or_null;

static void log_line(const char* format, ...) {
  const sc_platform* platform = g_config->platform;
  char line[LOG_LINE_BYTES];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(line, sizeof line, format, arguments);
  va_end(arguments);
  platform->log(platform->context, line);
}

static const char* borrow_record_or_null(const char* name,
                                         size_t* length_bytes) {
  const sc_platform* platform = g_config->platform;
  *length_bytes = 0;
  return platform->borrow_record_or_null(platform->context, name, length_bytes);
}

static void give_back_record(const char* bytes_or_null) {
  const sc_platform* platform = g_config->platform;
  if(bytes_or_null == NULL || platform->give_back_record_or_null == NULL) {
    return;
  }
  platform->give_back_record_or_null(platform->context, bytes_or_null);
}

static ft_lens load_the_lens_or_the_built_in_curve(void) {
  size_t length = 0;
  const char* text = borrow_record_or_null(LENS_RECORD, &length);
  if(text == NULL) {
    log_line("focus.txt: none; the built-in curve");
    return ft_lens_default;
  }
  ft_lens lens;
  ft_err error;
  int32_t parsed = ft_parse_lens(&lens, text, length, &error);
  give_back_record(text);
  if(parsed != 0) {
    log_line("focus.txt: %s; the built-in curve", error.message);
    return ft_lens_default;
  }
  log_line("focus.txt: this scanner's fit");
  return lens;
}

static void load_the_stored_faulty_pixels_for_the_next_task(void) {
  size_t length = 0;
  ft_faulty_list stored;
  ft_err error;
  const char* text = borrow_record_or_null(FAULTY_PIXELS_RECORD, &length);
  int32_t parsed = ft_parse_faulty_list(text, length, &stored, &error);
  give_back_record(text);
  if(parsed != 0) {
    log_line("faulty.txt: %s; only the scanner's own table", error.message);
    stored.added.count = 0;
  } else if(stored.added.count > 0) {
    log_line("faulty.txt: %" PRIu32 " added to the scanner's own table",
             stored.added.count);
  }
  sc_outputs_change_faulty_pixels(&stored.added, stored.scanner_id_or_empty);
}

static int32_t store_naming_the_scanner(const char* name, const char* text,
                                        size_t length,
                                        const char* scanner_id_or_empty) {
  const sc_platform* platform = g_config->platform;
  char* named = malloc(length + FT_SCANNER_MARK_BYTES);
  if(named == NULL) return -1;
  if(length > 0) memcpy(named, text, length);
  length = ft_replace_scanner_mark(named, length, scanner_id_or_empty);
  int32_t written =
    platform->store_write_atomically(platform->context, name, named, length);
  free(named);
  return written;
}

static int32_t store_for_the_connected_scanner(void* context, const char* name,
                                               const char* text,
                                               size_t length) {
  (void)context;
  char scanner_id_or_empty[SC_SCANNER_ID_LENGTH + 1];
  sc_copy_scanner_id_read_twice(scanner_id_or_empty);
  return store_naming_the_scanner(name, text, length, scanner_id_or_empty);
}

static bool is_without_its_scanner(const char* name, const char* text,
                                   size_t length) {
  if(text == NULL || length == 0) return false;
  if(strcmp(name, FAULTY_PIXELS_RECORD) != 0) {
    char owner[FT_SCANNER_ID_BYTES + 1];
    return ft_find_scanner_mark(text, length, owner) == false;
  }
  ft_faulty_list stored;
  ft_err error;
  return ft_parse_faulty_list(text, length, &stored, &error) == 0 &&
         ft_is_faulty_list_without_its_scanner(&stored);
}

static bool claim_for_the_connected_scanner(const char* name) {
  char scanner_id[SC_SCANNER_ID_LENGTH + 1];
  if(sc_copy_scanner_id_read_twice(scanner_id) == false) return false;
  size_t length = 0;
  const char* text = borrow_record_or_null(name, &length);
  bool is_to_claim = is_without_its_scanner(name, text, length);
  int32_t written =
    is_to_claim ? store_naming_the_scanner(name, text, length, scanner_id) : 0;
  give_back_record(text);
  if(written != 0) {
    log_line("%s: its scanner is not stored (the store failed)", name);
    return false;
  }
  if(is_to_claim) {
    log_line("%s: belongs to scanner %s from now on", name, scanner_id);
  }
  return is_to_claim;
}

static void use_the_stored_lens_from_the_next_task_on(void) {
  ft_lens lens = load_the_lens_or_the_built_in_curve();
  sc_queue_change_lens(&g_queue, &lens);
}

static void claim_the_stored_faulty_pixels(void) {
  if(claim_for_the_connected_scanner(FAULTY_PIXELS_RECORD)) {
    load_the_stored_faulty_pixels_for_the_next_task();
  }
}

static void claim_the_stored_files(void) {
  claim_the_stored_faulty_pixels();
  claim_for_the_connected_scanner(LIGHT_RECORD);
  if(claim_for_the_connected_scanner(LENS_RECORD)) {
    use_the_stored_lens_from_the_next_task_on();
  }
}

static int32_t store_the_focus_map(void* context, const char* text,
                                   size_t length) {
  (void)context;
  const sc_platform* platform = g_config->platform;
  int32_t written = platform->store_write_atomically(
    platform->context, FOCUSMAP_RECORD, text, length);
  if(written != 0) log_line("the focus map is not stored (the store failed)");
  return written;
}

void* sc_app_take_heap_memory_or_null(void* context, size_t bytes) {
  (void)context;
  return malloc(bytes);
}

void sc_app_give_back_heap_memory(void* context, void* bytes) {
  (void)context;
  free(bytes);
}

static int32_t store_the_focus_map_now(void) {
  const sc_focusmap_buffer buffer = {sc_app_take_heap_memory_or_null,
                                     sc_app_give_back_heap_memory, NULL};
  int32_t stored = sc_focusmap_flush(&g_focusmap, &buffer);
  if(stored == SC_FOCUSMAP_FLUSH_OUT_OF_MEMORY) {
    log_line("the focus map is not stored (out of memory)");
  }
  return stored;
}

static void set_the_record_aside(const char* name) {
  const sc_platform* platform = g_config->platform;
  if(platform->set_aside_record_or_null == NULL) return;
  platform->set_aside_record_or_null(platform->context, name);
}

static void load_the_focus_map_or_an_empty_one(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  char owner[FT_SCANNER_ID_BYTES + 1];
  char connected[SC_SCANNER_ID_LENGTH + 1];
  size_t length = 0;
  const char* text = borrow_record_or_null(FOCUSMAP_RECORD, &length);
  ft_find_scanner_mark(text, text != NULL ? length : 0, owner);
  bool is_of_another = sc_is_another_scanner_connected(owner, connected);
  if(is_of_another) {
    log_line(SC_OF_ANOTHER_SCANNER_FORMAT, "the focus map", owner, connected);
  }
  sc_focusmap_origin origin =
    sc_focusmap_load(&g_focusmap, is_of_another ? NULL : text, length, reason);
  give_back_record(text);
  switch(origin) {
    case SC_FOCUSMAP_MISSING:
      log_line("no focus map yet");
      break;
    case SC_FOCUSMAP_CORRUPT_STARTED_EMPTY:
      set_the_record_aside(FOCUSMAP_RECORD);
      log_line("the focus map is corrupt (%s): an empty one", reason);
      break;
    case SC_FOCUSMAP_LOADED:
      log_line("the focus map loaded");
      break;
  }
}

static void keep_the_focus_map_of_the_connected_scanner(void) {
  char owner[FT_SCANNER_ID_BYTES + 1];
  char connected[SC_SCANNER_ID_LENGTH + 1];
  if(sc_copy_scanner_id_read_twice(connected) == false) return;
  sc_focusmap_copy_scanner_id(&g_focusmap, owner);
  if(sc_is_another_scanner_connected(owner, connected)) {
    store_the_focus_map_now();
    load_the_focus_map_or_an_empty_one();
  }
  sc_focusmap_claim_for(&g_focusmap, connected);
}

typedef enum scanners_lens_use {
  KEEP_THE_LENS_IN_USE,
  STORE_THE_FIRST_LENS,
  REPLACE_THE_LENS_READ_BEFORE
} scanners_lens_use;

static scanners_lens_use choose_the_use_of_the_scanners_lens(
  const char* scanners_text, size_t scanners_length) {
  static const char READ_FROM_A_SCANNER[] =
    FT_FOCUS_TXT_OF_SCANNERS_POSITIONS_START;
  const size_t start_length = sizeof READ_FROM_A_SCANNER - 1;
  size_t length = 0;
  const char* text = borrow_record_or_null(LENS_RECORD, &length);
  if(text == NULL) return STORE_THE_FIRST_LENS;
  bool is_read_from_a_scanner =
    length >= start_length &&
    memcmp(text, READ_FROM_A_SCANNER, start_length) == 0;
  bool is_unchanged = length >= scanners_length &&
                      memcmp(text, scanners_text, scanners_length) == 0;
  give_back_record(text);
  return is_read_from_a_scanner && is_unchanged == false
           ? REPLACE_THE_LENS_READ_BEFORE
           : KEEP_THE_LENS_IN_USE;
}

static void store_and_use_the_scanners_lens(const char* text, size_t length,
                                            const char* scanner_id) {
  scanners_lens_use use = choose_the_use_of_the_scanners_lens(text, length);
  if(use == KEEP_THE_LENS_IN_USE) return;
  if(use == STORE_THE_FIRST_LENS &&
     sc_focusmap_get_status(&g_focusmap).holder_bucket_records > 0) {
    log_line(
      "focus.txt: none; the focus map was learned on the built-in "
      "curve, which stays");
    return;
  }
  bool is_the_map_learned_on_the_replaced_lens =
    use == REPLACE_THE_LENS_READ_BEFORE;
  if((is_the_map_learned_on_the_replaced_lens &&
      sc_focusmap_empty_and_store(&g_focusmap) != 0) ||
     store_naming_the_scanner(LENS_RECORD, text, length, scanner_id) != 0) {
    log_line("the scanner's motor positions are not used: the store failed");
    return;
  }
  log_line("focus.txt: made from the motor positions in scanner %s",
           scanner_id);
  use_the_stored_lens_from_the_next_task_on();
}

static void follow_the_scanners_motor_positions_without_a_lens_of_our_own(
  void) {
  ft_motor_positions_page positions;
  if(sc_take_offered_motor_positions(&positions) == false) return;
  char connected[SC_SCANNER_ID_LENGTH + 1];
  if(sc_copy_scanner_id_read_twice(connected) == false ||
     strcmp(positions.scanner_id, connected) != 0) {
    return;
  }
  char* text = malloc(LENS_TEXT_OF_MOTOR_POSITIONS_BYTES);
  if(text == NULL) {
    log_line("the scanner's motor positions are not used: out of memory");
    return;
  }
  ft_err error;
  size_t length = 0;
  if(ft_make_focus_txt_of_motor_positions_page(
       &positions, text, LENS_TEXT_OF_MOTOR_POSITIONS_BYTES, &length, &error) ==
     0) {
    store_and_use_the_scanners_lens(text, length, connected);
  } else {
    log_line("the scanner's motor positions are not used: %s", error.message);
  }
  free(text);
}

static int32_t check_scanner_file(void* context, const char* name,
                                  const char* text, size_t length,
                                  char reason[SC_API_REASON_MAX]) {
  ft_err error;
  int32_t result;
  (void)context;
  if(strcmp(name, LENS_RECORD) == 0) {
    ft_lens lens;
    result = ft_parse_lens(&lens, text, length, &error);
  } else if(strcmp(name, FAULTY_PIXELS_RECORD) == 0) {
    ft_faulty_list faulty;
    result = ft_parse_faulty_list(text, length, &faulty, &error);
  } else if(strcmp(name, SC_API_DARK_LEVELS_NAME) == 0) {
    bool is_history = ft_is_dark_history((const uint8_t*)text, length);
    result = is_history ? 0 : ft_fail(&error, "not a history of dark levels");
  } else {
    ft_dmax_table table;
    result = ft_parse_dmax_table(&table, text, length, &error);
  }
  if(result != 0) snprintf(reason, SC_API_REASON_MAX, "%s", error.message);
  return result != 0 ? -1 : 0;
}

static void load_the_stored_file_for_the_next_task(void* context,
                                                   const char* name) {
  (void)context;
  if(strcmp(name, FAULTY_PIXELS_RECORD) == 0) {
    load_the_stored_faulty_pixels_for_the_next_task();
    if(sc_queue_has_job(&g_queue) == false) claim_the_stored_faulty_pixels();
  }
  if(strcmp(name, LENS_RECORD) == 0) {
    use_the_stored_lens_from_the_next_task_on();
  }
}

static void drop_unsaved_data_when_no_page_is_alive(void* context) {
  (void)context;
  sc_data_drop(sc_outputs_data_ring());
}

static void stop_task_nobody_reads(void* context, uint32_t task) {
  (void)context;
  log_line("task %" PRIu32 ": no reader: it stops", task);
  sc_queue_delete(&g_queue, task);
}

static void start_events_outputs_and_ledger(void) {
  const sc_platform* platform = g_config->platform;
  sc_events_init(&g_events, g_config->run_id);
  sc_events_set_wake(&g_events, platform->wake, platform->context);
  sc_outputs_config outputs;
  memset(&outputs, 0, sizeof outputs);
  outputs.running_scan_abort_flag = &g_queue.abort;
  outputs.progress_line_events = &g_events;
  outputs.platform = platform;
  outputs.test_knobs = g_config->outputs_test_knobs;
  sc_outputs_init(&outputs);
  sc_data_set_wake(sc_outputs_data_ring(), platform->wake, platform->context);
  sc_ledger_init(&g_ledger, g_config->run_id);
}

static void start_microcode_and_scanner(void) {
  memset(&g_microcode, 0, sizeof g_microcode);
  g_microcode.data = g_config->microcode_data;
  g_microcode.data_mapped_or_null = g_config->microcode_data_mapped_or_null;
  g_microcode.known = g_config->known_microcode;
  g_microcode.known_count = g_config->known_microcode_count;
  g_microcode.queue = &g_queue;
  g_microcode.events = &g_events;
  g_microcode.platform = g_config->platform;
  sc_microcode_init(&g_microcode);
  if(g_config->before_the_first_open_or_null != NULL)
    g_config->before_the_first_open_or_null();
  memset(&g_scanner, 0, sizeof g_scanner);
  g_scanner.message = sc_outputs_message_target();
  g_scanner.image = sc_microcode_image();
  g_scanner.watcher = sc_microcode_watcher();
  sc_scanner_init(&g_scanner);
}

static void start_queue_and_api(const ft_lens* lens) {
  const sc_platform* platform = g_config->platform;
  sc_queue_config queue;
  memset(&queue, 0, sizeof queue);
  queue.changed = platform->wake;
  queue.changed_context = platform->context;
  queue.lens = lens;
  queue.lamp = QUEUE_SCAN_LAMP_LEVEL;
  queue.first_hold_ms = SC_SCANNER_WARM_LAMP_FIRST_HOLD_MS;
  queue.outputs = sc_outputs_for_queue();
  queue.scanner = sc_scanner_for_queue();
  queue.ledger = &g_ledger;
  queue.monotonic_ms_or_null = platform->now_ms;
  queue.clock_context = platform->context;
  queue.message = sc_outputs_message_target();
  sc_queue_init(&g_queue, &queue);
  sc_data_watch(sc_outputs_data_ring(), platform->now_ms,
                stop_task_nobody_reads, platform->context);
  sc_api_config api;
  memset(&api, 0, sizeof api);
  api.queue = &g_queue;
  api.ledger = &g_ledger;
  api.focusmap = &g_focusmap;
  api.store_the_focus_map_now = store_the_focus_map_now;
  api.events = &g_events;
  api.platform = platform;
  api.controller_alive_ms = g_config->controller_alive_ms;
  api.version = g_config->version;
  api.check_file = check_scanner_file;
  api.store_for_the_connected_scanner_or_null = store_for_the_connected_scanner;
  api.after_storing_file_or_null = load_the_stored_file_for_the_next_task;
  api.data_ring = sc_outputs_data_ring();
  api.data_socket_ping_ms = g_config->data_socket_ping_ms;
  api.on_no_page_alive_or_null = drop_unsaved_data_when_no_page_is_alive;
  sc_api_init(&g_api, &api);
}

static void give_body_memory(void* context, char* body) {
  (void)context;
  free(body);
}

static int32_t reply_to_a_websocket_upgrade_without_a_got_entry(
  const char* key, char* out, size_t capacity) {
  return sc_ws_handshake_reply(key, out, capacity);
}

static bool is_the_microcode_path(const sc_conn_request* request) {
  return request->is_plain_http_on_https_port == false &&
         strcmp(request->head->decoded_path, SC_APP_MICROCODE_PATH) == 0;
}

static void route_microcode(const sc_conn_request* request,
                            sc_api_reply* reply) {
  const sc_http_request* head = request->head;
  sc_api_touch(&g_api, head->token);
  if(strcmp(head->method, "GET") != 0) {
    sc_api_reply_error(reply, 405, "GET or POST only");
    return;
  }
  sc_microcode_get(reply);
}

static bool is_the_microcode_send_path(const sc_http_request* head) {
  return strcmp(head->decoded_path, SC_APP_MICROCODE_SEND_PATH) == 0;
}

static void route_microcode_send(const sc_http_request* head,
                                 sc_api_reply* reply) {
  sc_api_check caller = sc_api_touch(&g_api, head->token);
  if(strcmp(head->method, "POST") != 0) {
    sc_api_reply_error(reply, 405, "POST only");
    return;
  }
  switch(caller) {
    case SC_API_CONTROLLER:
      sc_microcode_send(reply, sc_queue_has_job(&g_queue));
      return;
    case SC_API_NO_TOKEN:
      sc_api_reply_error(reply, 401, "no token: claim the session first");
      return;
    case SC_API_WRONG_TOKEN:
      sc_api_reply_error(reply, 403, "not the controller");
      return;
  }
}

static sc_conn_body_destination choose_where_the_microcode_upload_goes(
  const sc_http_request* head, sc_api_reply* refusal) {
  switch(sc_api_touch(&g_api, head->token)) {
    case SC_API_CONTROLLER:
      break;
    case SC_API_NO_TOKEN:
      return sc_conn_refuse_the_body(refusal, 401,
                                     "no token: claim the session first");
    case SC_API_WRONG_TOKEN:
      return sc_conn_refuse_the_body(refusal, 403, "not the controller");
  }
  char phrase[sizeof FT_MICROCODE_UNVERIFIED_PHRASE + 1] = "";
  if(head->raw_query != NULL &&
     sc_http_param(head->raw_query, "unverified", phrase, sizeof phrase) != 0) {
    phrase[0] = '\0';
  }
  return sc_microcode_upload_destination(refusal, head->content_length,
                                         sc_queue_has_job(&g_queue), phrase);
}

static sc_conn_body_destination choose_where_the_body_goes(
  void* context, const sc_conn_request* request, sc_api_reply* refusal) {
  (void)context;
  const sc_http_request* head = request->head;
  if(is_the_microcode_path(request)) {
    bool is_get = strcmp(head->method, "GET") == 0;
    bool is_post = strcmp(head->method, "POST") == 0;
    if(is_get == false && is_post == false)
      return sc_conn_refuse_the_body(refusal, 405, "GET or POST only");
    if(is_post) return choose_where_the_microcode_upload_goes(head, refusal);
  }
  uint64_t length = head->content_length;
  if(length > SC_APP_REQUEST_BODY_MAX_BYTES)
    return sc_conn_refuse_the_body(refusal, 413, SC_HTTP_BAD_REQUEST_MESSAGE);
  char* memory = length > 0 ? malloc((size_t)length + 1) : NULL;
  return sc_conn_body_in_memory_or_503(memory, length, refusal);
}

static void redirect_to_https_on_the_same_host(const sc_conn_request* request,
                                               sc_api_reply* reply) {
  char location[SC_API_FIXED_MAX];
  const sc_http_request* head = request->head;
  const char* host = head->host != NULL ? head->host : "";
  ft_err error;
  if(sc_app_redirect_location(location, sizeof location, host, head->raw_target,
                              true, &error) != 0) {
    sc_api_reply_error(reply, 400, error.message);
    return;
  }
  sc_api_reply_redirect(reply, location);
}

static sc_api_route_result route(void* context, const sc_conn_request* request,
                                 sc_api_reply* reply) {
  (void)context;
  const sc_http_request* head = request->head;
  if(request->is_plain_http_on_https_port) {
    redirect_to_https_on_the_same_host(request, reply);
    return SC_API_REPLIED;
  }
  if(is_the_microcode_path(request)) {
    route_microcode(request, reply);
    return SC_API_REPLIED;
  }
  if(is_the_microcode_send_path(head)) {
    route_microcode_send(head, reply);
    return SC_API_REPLIED;
  }
  if(sc_portal_route(request, reply)) return SC_API_REPLIED;
  sc_api_request api_request = {
    head->method,       head->decoded_path,  head->raw_query,
    head->token,        head->if_none_match, head->last_event_id,
    head->is_websocket, request->body,       request->body_length};
  keep_the_focus_map_of_the_connected_scanner();
  follow_the_scanners_motor_positions_without_a_lens_of_our_own();
  return sc_api_route(&g_api, &api_request, reply);
}

static void make_the_connection_config(void) {
  memset(&g_conn, 0, sizeof g_conn);
  g_conn.api = &g_api;
  g_conn.route = route;
  g_conn.choose_the_body_destination = choose_where_the_body_goes;
  g_conn.give_body_memory = give_body_memory;
  g_conn.memory.take_or_null = sc_app_take_heap_memory_or_null;
  g_conn.memory.give_back = sc_app_give_back_heap_memory;
  g_conn.websocket_reply = reply_to_a_websocket_upgrade_without_a_got_entry;
  g_conn.idle_close_ms = SC_APP_KEPT_CONNECTION_IDLE_MS;
}

static void load_the_holders(void) {
  const ft_holder_file* files = g_config->holder_files_or_null_for_the_embedded;
  uint32_t count = g_config->holder_file_count;
  if(files == NULL) {
    files = sc_embedded_holder_files;
    count = sc_embedded_holder_file_count;
  }
  if(ft_load_holders(files, count) != 0)
    log_line("holder definitions: too many files; none loaded");
}

int32_t sc_app_start(const sc_app_config* config_outliving_the_run) {
  g_config = config_outliving_the_run;
  memset(&g_poll, 0, sizeof g_poll);
  load_the_holders();
  ft_lens lens = load_the_lens_or_the_built_in_curve();
  sc_focusmap_init(&g_focusmap, store_the_focus_map, NULL);
  load_the_focus_map_or_an_empty_one();
  start_events_outputs_and_ledger();
  load_the_stored_faulty_pixels_for_the_next_task();
  start_microcode_and_scanner();
  start_queue_and_api(&lens);
  make_the_connection_config();
  if(sc_scanner_post_first_open(&g_queue) == false)
    log_line("cannot post the scanner's first open");
  if(sc_queue_start(&g_queue) != 0) {
    log_line("the executor did not start");
    return -1;
  }
  return 0;
}

const sc_conn_config* sc_app_conn_config(void) { return &g_conn; }

static uint32_t run_the_api_watchdog_when_due(uint32_t now_ms) {
  uint32_t period_ms =
    sc_api_alive_ms(&g_api) / API_WATCHDOG_CHECKS_PER_ALIVE_MIN;
  if(period_ms > API_WATCHDOG_PERIOD_MAX_MS) {
    period_ms = API_WATCHDOG_PERIOD_MAX_MS;
  }
  uint32_t since_ms = now_ms - g_poll.watchdog_ran_ms;
  if(g_poll.has_run_the_watchdog && since_ms < period_ms) {
    return period_ms - since_ms;
  }
  g_poll.has_run_the_watchdog = true;
  g_poll.watchdog_ran_ms = now_ms;
  sc_api_run_watchdog(&g_api);
  return period_ms;
}

static bool has_a_task_newer_than_the_newest_seen(void) {
  sc_task_status task;
  bool has_newer = false;
  while(sc_queue_status_after(&g_queue, g_poll.newest_task_id, &task, NULL)) {
    g_poll.newest_task_id = task.id;
    has_newer = true;
  }
  return has_newer;
}

static void publish_the_queue_and_flush_the_focus_map_at_job_end(void) {
  sc_queue_status status;
  sc_queue_status_after(&g_queue, UINT32_MAX, NULL, &status);
  if(g_poll.has_published_the_queue == false ||
     status.revision != g_poll.published_revision) {
    sc_events_queue(&g_events);
    g_poll.published_revision = status.revision;
    g_poll.has_published_the_queue = true;
  }
  if(has_a_task_newer_than_the_newest_seen()) g_poll.had_job = true;
  bool has_job = sc_queue_has_job(&g_queue);
  bool is_job_end = g_poll.had_job && has_job == false;
  if(is_job_end) {
    keep_the_focus_map_of_the_connected_scanner();
    follow_the_scanners_motor_positions_without_a_lens_of_our_own();
    store_the_focus_map_now();
    claim_the_stored_files();
  }
  g_poll.had_job = has_job;
}

static void log_a_status_line_starting(const char* start) {
  const sc_platform* platform = g_config->platform;
  char line[LOG_LINE_BYTES];
  size_t start_length = (size_t)snprintf(line, sizeof line, "%s", start);
  platform->append_status(platform->context, line + start_length,
                          sizeof line - start_length);
  platform->log(platform->context, line);
}

static void log_the_status_as_the_page_fell_behind_if_wished(void) {
  if(sc_outputs_take_the_stall_status_wish()) {
    log_a_status_line_starting(SC_PLATFORM_LONGEST_STATUS_LINE_START);
  }
}

static uint32_t log_the_status_when_due(uint32_t now_ms) {
  if(g_poll.has_status_clock == false) {
    g_poll.has_status_clock = true;
    g_poll.status_logged_ms = now_ms;
  }
  uint32_t since_ms = now_ms - g_poll.status_logged_ms;
  if(since_ms < SC_APP_STATUS_LOG_PERIOD_MS) {
    return SC_APP_STATUS_LOG_PERIOD_MS - since_ms;
  }
  g_poll.status_logged_ms = now_ms;
  log_a_status_line_starting(STATUS_LINE_START);
  return SC_APP_STATUS_LOG_PERIOD_MS;
}

static uint32_t twice_up_to_the_most_after_failed_remakes(uint32_t period_ms) {
  if(period_ms >= SC_APP_NAMES_LOOK_PERIOD_AFTER_FAILED_REMAKES_MAX_MS / 2)
    return SC_APP_NAMES_LOOK_PERIOD_AFTER_FAILED_REMAKES_MAX_MS;
  return period_ms * 2;
}

static uint32_t names_look_period_after(sc_tls_recertified outcome) {
  switch(outcome) {
    case SC_TLS_CERTIFICATE_KEPT:
    case SC_TLS_CERTIFICATE_REMADE:
      return SC_APP_NAMES_LOOK_PERIOD_MS;
    case SC_TLS_CERTIFICATE_NOT_REMADE_YET:
      return twice_up_to_the_most_after_failed_remakes(
        g_poll.names_look_period_ms);
  }
  return SC_APP_NAMES_LOOK_PERIOD_MS;
}

static uint32_t look_at_the_names_when_due(uint32_t now_ms) {
  if(sc_tls_ssl_config_or_null() == NULL) return NOTHING_DUE_MS;
  if(g_poll.has_names_clock == false) {
    g_poll.has_names_clock = true;
    g_poll.names_looked_ms = now_ms;
    g_poll.names_look_period_ms = SC_APP_NAMES_LOOK_PERIOD_MS;
  }
  uint32_t since_ms = now_ms - g_poll.names_looked_ms;
  if(since_ms < g_poll.names_look_period_ms)
    return g_poll.names_look_period_ms - since_ms;
  g_poll.names_looked_ms = now_ms;
  sc_machine_addresses addresses;
  memset(&addresses, 0, sizeof addresses);
  g_config->list_the_addresses(&addresses);
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  sc_tls_recertified outcome = sc_tls_recertify_if_the_names_changed(&names);
  if(outcome == SC_TLS_CERTIFICATE_REMADE && g_tls_server_or_null != NULL)
    sc_server_drop_handshakes(g_tls_server_or_null);
  g_poll.names_look_period_ms = names_look_period_after(outcome);
  return g_poll.names_look_period_ms;
}

static bool is_the_scans_drain_urgent(void* data_ring) {
  return sc_data_is_drain_urgent(data_ring);
}

void sc_app_renew_the_handshakes_of(sc_server* tls_server) {
  g_tls_server_or_null = tls_server;
  sc_server_hold_full_handshakes_while(tls_server, is_the_scans_drain_urgent,
                                       sc_outputs_data_ring());
}

int32_t sc_app_import_microcode_if_none_stored(
  const char* source, const uint8_t* image_or_null, size_t length_bytes,
  const char* unread_reason_or_null) {
  if(sc_microcode_is_stored()) return 0;
  if(image_or_null == NULL) {
    log_line(
      "%s: not imported: %s", source,
      unread_reason_or_null != NULL ? unread_reason_or_null : "not read");
    return -1;
  }
  char reason[SC_MICROCODE_REASON_BYTES];
  if(sc_microcode_import_if_none_stored(image_or_null, length_bytes, reason) !=
     0) {
    log_line("%s: not imported: %s", source, reason);
    return -1;
  }
  log_line("microcode: imported %s", source);
  return 0;
}

static uint32_t sooner_ms(uint32_t first_ms, uint32_t second_ms) {
  return first_ms < second_ms ? first_ms : second_ms;
}

uint32_t sc_app_poll(uint32_t now_ms) {
  uint32_t due_ms = run_the_api_watchdog_when_due(now_ms);
  log_the_status_as_the_page_fell_behind_if_wished();
  publish_the_queue_and_flush_the_focus_map_at_job_end();
  due_ms = sooner_ms(due_ms, look_at_the_names_when_due(now_ms));
  return sooner_ms(due_ms, log_the_status_when_due(now_ms));
}

int32_t sc_app_stop(void) {
  log_line("stopping");
  int32_t parked = sc_queue_stop(&g_queue);
  store_the_focus_map_now();
  sc_events_stop(&g_events);
  sc_scanner_close();
  log_line(parked == 0 ? "stopped" : "stopped (the park failed)");
  return parked == 0 ? 0 : -1;
}

static bool is_host_character(char character) {
  bool is_letter = (character >= 'a' && character <= 'z') ||
                   (character >= 'A' && character <= 'Z');
  bool is_digit = character >= '0' && character <= '9';
  return is_letter || is_digit || strchr("-._:[]", character) != NULL;
}

static bool is_host_usable(const char* host) {
  for(const char* at = host; *at != '\0'; at++) {
    if(is_host_character(*at) == false) return false;
  }
  return true;
}

static size_t get_length_without_the_port(const char* host) {
  size_t length = strlen(host);
  size_t port_colon_or_length = length;
  for(size_t index = 0; index < length; index++) {
    if(host[index] == ':') port_colon_or_length = index;
    if(host[index] == ']') port_colon_or_length = length;
  }
  return port_colon_or_length;
}

static const char* fallback_host_or_null_before_the_start(void) {
  if(g_config == NULL) return NULL;
  return g_config->redirect_fallback_host;
}

int32_t sc_app_redirect_location(char* out, size_t capacity,
                                 const char* host_or_empty, const char* target,
                                 bool is_port_kept, ft_err* error) {
  const char* host = host_or_empty;
  if(host[0] == '\0') host = fallback_host_or_null_before_the_start();
  if(host == NULL || host[0] == '\0' || is_host_usable(host) == false)
    return ft_fail(error, SC_APP_NO_HOST_ERROR);
  if(target[0] != '/') return ft_fail(error, SC_APP_NOT_A_PATH_ERROR);
  size_t scheme_length = strlen(HTTPS_SCHEME);
  size_t host_length =
    is_port_kept ? strlen(host) : get_length_without_the_port(host);
  size_t target_length = strlen(target);
  if(scheme_length + host_length + target_length >= capacity)
    return ft_fail(error, SC_APP_TOO_LONG_TO_REDIRECT_ERROR);
  memcpy(out, HTTPS_SCHEME, scheme_length);
  memcpy(out + scheme_length, host, host_length);
  memcpy(out + scheme_length + host_length, target, target_length + 1);
  return 0;
}

sc_events* sc_app_events(void) { return &g_events; }

bool sc_app_has_job(void) { return sc_queue_has_job(&g_queue); }

sc_api_check sc_app_touch(const char* token_or_empty) {
  return sc_api_touch(&g_api, token_or_empty);
}
