/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "flash_ram.h"
#include "ft_microcode.h"
#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_app.h"
#include "sc_conn.h"
#include "sc_http.h"
#include "sc_platform.h"
#include "sc_tls.h"
#include "sc_ws.h"
#include "test/ftest.h"

#define LOG_TEXT_BYTES 65536
#define RECORDS_MAX 4
#define SET_ASIDE_NAMES_MAX 4
#define RECORD_NAME_BYTES 32
#define ANSWER_TEXT_BYTES 16384
#define REQUEST_PATH_BYTES 256
#define TOKEN_TEXT_BYTES 64
#define FAKE_STATUS_TEXT "the fake's numbers"
#define FALLBACK_HOST "192.168.4.1"
#define LOCAL_ADDRESS_THE_APP_DOES_NOT_LOOK_AT 0
#define ERROR_JSON(text) "{\"error\":\"" text "\"}"
#define CONTROLLER_ALIVE_MS 30000
#define DATA_SOCKET_PING_MS 15000
#define RUN_ID 7
#define VERSION "1.2.3"
#define REAL_MS_FOR_A_FAKE_TASK_AT_MOST 20000
#define REAL_MS_PER_LOOK 5
#define NS_PER_MS 1000000L
#define MS_PER_SECOND 1000
#define WEBSOCKET_REPLY_BYTES 256
#define RFC_KEY "dGhlIHNhbXBsZSBub25jZQ=="
#define CERTIFICATE_DAY 20000
#define IPV4_BYTES 4
#define MACHINE_DNS_NAME "scanner.local"
#define NAMES_CLOCK_START_MS 1000
#define NEW_CERTIFICATE_LOGGED "a new TLS certificate for "
#define REMAKE_FAILED_LOGGED "tls: no certificate for the new names yet"
#define GOOD_FOCUS_TEXT \
  "film = 1468601\nw = 268105\nfl = 317836\np = 0.00034799\n"
#define FOCUSMAP_HEAD                                           \
  "# focusmap 3\n"                                              \
  "# holder scale peaks offset/date/crops/miss/width/top ...\n" \
  "# holder scale offset offset conf date\n"                    \
  "# holder scale edge strips blocks mean_nm m2_nm2\n"
#define FOCUSMAP_LINE "24x217 4000 offset -350 3 20261114\n"
#define PREVIEW_THEN_HOME                                                    \
  "{\"strip\":\"a\",\"kind\":\"preview\",\"name\":\"pv\",\"then\":\"home\"," \
  "\"holder\":\"24x217\"}"
#define PREVIEW_THEN_WAIT                                                    \
  "{\"strip\":\"a\",\"kind\":\"preview\",\"name\":\"pv\",\"then\":\"wait\"," \
  "\"holder\":\"24x217\"}"
#define PARK_SET_WINDOW_AS_LOGGED                                \
  " 80 84 24000000000000540000 "                                 \
  "000000000000004c00000225510000000000000000000000000000000000" \
  "00000000000000000000000000000000000000000001000200010006b731" \
  "000da8e400005fb40000000200001e0001010000000000b4"

typedef struct fake_record {
  char name[RECORD_NAME_BYTES];
  char* bytes_or_null;
  size_t length;
  uint32_t writes;
} fake_record;

typedef struct answer {
  sc_api_route_result result;
  int code;
  char text[ANSWER_TEXT_BYTES];
} answer;

static pthread_mutex_t g_fake_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_log[LOG_TEXT_BYTES];
static fake_record g_records[RECORDS_MAX];
static char g_set_aside[SET_ASIDE_NAMES_MAX][RECORD_NAME_BYTES];
static uint32_t g_set_aside_count;
static int32_t g_records_lent;
static uint8_t g_random_byte;
static flash_ram g_ram;
static sc_flash g_flash;
static sc_app_config g_config;
static char g_token[TOKEN_TEXT_BYTES];
static sc_machine_addresses g_machine_addresses;
static uint32_t g_names_looks;
static uint32_t g_certificates_logged_before_the_looks;

static uint32_t read_real_clock(void* context) {
  (void)context;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  uint64_t ms = (uint64_t)now.tv_sec * MS_PER_SECOND +
                (uint64_t)now.tv_nsec / (uint64_t)NS_PER_MS;
  return (uint32_t)(ms & UINT32_MAX);
}

static int32_t fill_counting_bytes(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  pthread_mutex_lock(&g_fake_lock);
  for(size_t index = 0; index < n; index++) bytes[index] = g_random_byte++;
  pthread_mutex_unlock(&g_fake_lock);
  return 0;
}

static void keep_log_line(void* context, const char* line_without_newline) {
  (void)context;
  pthread_mutex_lock(&g_fake_lock);
  size_t length = strlen(g_log);
  snprintf(g_log + length, sizeof g_log - length, "%s\n", line_without_newline);
  pthread_mutex_unlock(&g_fake_lock);
}

static fake_record* find_record_locked(const char* name) {
  for(uint32_t index = 0; index < RECORDS_MAX; index++) {
    if(strcmp(g_records[index].name, name) == 0) return &g_records[index];
  }
  return NULL;
}

static fake_record* find_or_make_record_locked(const char* name) {
  fake_record* record = find_record_locked(name);
  if(record != NULL) return record;
  record = find_record_locked("");
  CHECK(record != NULL);
  snprintf(record->name, sizeof record->name, "%s", name);
  return record;
}

static void put_record_locked(fake_record* record, const char* bytes,
                              size_t n) {
  free(record->bytes_or_null);
  record->bytes_or_null = malloc(n + 1);
  CHECK(record->bytes_or_null != NULL);
  memcpy(record->bytes_or_null, bytes, n);
  record->bytes_or_null[n] = '\0';
  record->length = n;
}

static int32_t write_record(void* context, const char* name, const char* bytes,
                            size_t n) {
  (void)context;
  pthread_mutex_lock(&g_fake_lock);
  fake_record* record = find_or_make_record_locked(name);
  put_record_locked(record, bytes, n);
  record->writes++;
  pthread_mutex_unlock(&g_fake_lock);
  return 0;
}

static void reply_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  pthread_mutex_lock(&g_fake_lock);
  fake_record* record = find_record_locked(name);
  if(record == NULL || record->bytes_or_null == NULL) {
    sc_api_reply_error(reply, 404, "no such file");
  } else {
    sc_api_reply_bytes(reply, 200, "text/plain; charset=utf-8", "no-store",
                       record->bytes_or_null, record->length);
  }
  pthread_mutex_unlock(&g_fake_lock);
}

static void reply_no_page(void* context, sc_api_reply* reply, const char* name,
                          const char* if_none_match_or_empty) {
  (void)context;
  (void)name;
  (void)if_none_match_or_empty;
  sc_api_reply_error(reply, 404, "no such file");
}

static const char* borrow_record(void* context, const char* name,
                                 size_t* length_bytes) {
  (void)context;
  pthread_mutex_lock(&g_fake_lock);
  fake_record* record = find_record_locked(name);
  const char* bytes = record != NULL ? record->bytes_or_null : NULL;
  if(bytes != NULL) {
    *length_bytes = record->length;
    g_records_lent++;
  }
  pthread_mutex_unlock(&g_fake_lock);
  return bytes;
}

static void give_back_record(void* context, const char* bytes) {
  (void)context;
  (void)bytes;
  pthread_mutex_lock(&g_fake_lock);
  g_records_lent--;
  pthread_mutex_unlock(&g_fake_lock);
}

static void set_record_aside(void* context, const char* name) {
  (void)context;
  pthread_mutex_lock(&g_fake_lock);
  CHECK(g_set_aside_count < SET_ASIDE_NAMES_MAX);
  snprintf(g_set_aside[g_set_aside_count++], RECORD_NAME_BYTES, "%s", name);
  fake_record* record = find_record_locked(name);
  if(record != NULL) {
    free(record->bytes_or_null);
    memset(record, 0, sizeof *record);
  }
  pthread_mutex_unlock(&g_fake_lock);
}

static void wake_nobody(void* context) { (void)context; }

static void append_fake_status(void* context, char* out, size_t capacity) {
  (void)context;
  snprintf(out, capacity, "%s", FAKE_STATUS_TEXT);
}

static const sc_platform g_platform = {
  .now_ms = read_real_clock,
  .random = fill_counting_bytes,
  .log = keep_log_line,
  .store_write_atomically = write_record,
  .reply_record_no_store_or_404 = reply_record,
  .reply_page_or_404 = reply_no_page,
  .borrow_record_or_null = borrow_record,
  .give_back_record_or_null = give_back_record,
  .set_aside_record_or_null = set_record_aside,
  .wake = wake_nobody,
  .append_status = append_fake_status,
};

static void list_the_fake_machines_addresses(sc_machine_addresses* addresses) {
  g_names_looks++;
  *addresses = g_machine_addresses;
}

static bool is_logged(const char* text) {
  pthread_mutex_lock(&g_fake_lock);
  bool is_found = strstr(g_log, text) != NULL;
  pthread_mutex_unlock(&g_fake_lock);
  return is_found;
}

static uint32_t count_log_lines_starting(const char* text) {
  uint32_t count = 0;
  pthread_mutex_lock(&g_fake_lock);
  const char* line = g_log;
  while(*line != '\0') {
    if(strncmp(line, text, strlen(text)) == 0) count++;
    const char* end = strchr(line, '\n');
    if(end == NULL) break;
    line = end + 1;
  }
  pthread_mutex_unlock(&g_fake_lock);
  return count;
}

static bool is_status_line_ending_with_the_fake_text(void) {
  const char* want = "status: " FAKE_STATUS_TEXT "\n";
  return is_logged(want);
}

static uint32_t count_writes(const char* name) {
  pthread_mutex_lock(&g_fake_lock);
  fake_record* record = find_record_locked(name);
  uint32_t writes = record != NULL ? record->writes : 0;
  pthread_mutex_unlock(&g_fake_lock);
  return writes;
}

static void forget_every_record(void) {
  pthread_mutex_lock(&g_fake_lock);
  for(uint32_t index = 0; index < RECORDS_MAX; index++) {
    free(g_records[index].bytes_or_null);
    memset(&g_records[index], 0, sizeof g_records[index]);
  }
  g_set_aside_count = 0;
  g_records_lent = 0;
  g_log[0] = '\0';
  pthread_mutex_unlock(&g_fake_lock);
}

static void store_record_before_the_start(const char* name, const char* text) {
  pthread_mutex_lock(&g_fake_lock);
  put_record_locked(find_or_make_record_locked(name), text, strlen(text));
  pthread_mutex_unlock(&g_fake_lock);
}

static void make_config(void) {
  memset(&g_config, 0, sizeof g_config);
  g_config.platform = &g_platform;
  g_config.microcode_data = &g_flash;
  g_config.known_microcode = ft_microcode_tested;
  g_config.known_microcode_count = ft_microcode_tested_count;
  g_config.run_id = RUN_ID;
  g_config.version = VERSION;
  g_config.controller_alive_ms = CONTROLLER_ALIVE_MS;
  g_config.data_socket_ping_ms = DATA_SOCKET_PING_MS;
  g_config.redirect_fallback_host = FALLBACK_HOST;
  g_config.outputs_test_knobs.is_every_record_acked_at_once = true;
  g_config.list_the_addresses = list_the_fake_machines_addresses;
}

static void prepare(void) {
  forget_every_record();
  flash_ram_init(&g_ram, &g_flash);
  make_config();
  g_token[0] = '\0';
}

static void start(void) { CHECK(sc_app_start(&g_config) == 0); }

static void finish(void) {
  sc_app_stop();
  CHECK(g_records_lent == 0);
}

static void pull_whole_reply(sc_api_reply* reply, char* text, size_t capacity) {
  static char piece[SC_API_PULL_MIN];
  size_t length = 0;
  int32_t n;
  while((n = sc_api_reply_pull(reply, piece, sizeof piece)) > 0) {
    CHECK(length + (size_t)n < capacity);
    if(length + (size_t)n >= capacity) break;
    memcpy(text + length, piece, (size_t)n);
    length += (size_t)n;
  }
  text[length] = '\0';
  sc_api_reply_end(reply);
}

static void fill_the_head(sc_http_request* head, const char* method,
                          const char* target, const char* host,
                          const char* token, uint32_t content_length) {
  memset(head, 0, sizeof *head);
  const char* query = strchr(target, '?');
  size_t path_length =
    query != NULL ? (size_t)(query - target) : strlen(target);
  head->method = method;
  head->raw_target = target;
  snprintf(head->decoded_path, sizeof head->decoded_path, "%.*s",
           (int)path_length, target);
  head->raw_query = query != NULL ? query + 1 : "";
  head->host = host;
  head->last_event_id = "";
  head->if_none_match = "";
  snprintf(head->token, sizeof head->token, "%s", token);
  head->websocket_key = "";
  head->content_length = content_length;
  head->is_keep_alive = true;
}

static answer route_as_sent(const char* method, const char* target,
                            const char* host, const char* token,
                            const char* body,
                            bool is_plain_http_on_https_port) {
  static sc_http_request head;
  static sc_api_reply reply;
  static answer got;
  memset(&head, 0, sizeof head);
  memset(&reply, 0, sizeof reply);
  memset(&got, 0, sizeof got);
  fill_the_head(&head, method, target, host, token, (uint32_t)strlen(body));
  sc_conn_request request = {&head, body, strlen(body),
                             is_plain_http_on_https_port,
                             LOCAL_ADDRESS_THE_APP_DOES_NOT_LOOK_AT};
  reply.head.is_keep_alive = !is_plain_http_on_https_port;
  const sc_conn_config* conn = sc_app_conn_config();
  got.result = conn->route(conn->route_context, &request, &reply);
  got.code = reply.head.code;
  if(got.result == SC_API_REPLIED) {
    pull_whole_reply(&reply, got.text, sizeof got.text);
  }
  return got;
}

static answer route(const char* method, const char* target, const char* body) {
  return route_as_sent(method, target, "scanner.local", g_token, body, false);
}

typedef struct chosen {
  sc_conn_body_destination destination;
  int code;
  char text[ANSWER_TEXT_BYTES];
} chosen;

static chosen choose_as_sent(const char* method, const char* target,
                             const char* token, uint32_t content_length) {
  static sc_http_request head;
  static sc_api_reply reply;
  static chosen got;
  memset(&reply, 0, sizeof reply);
  memset(&got, 0, sizeof got);
  fill_the_head(&head, method, target, "scanner.local", token, content_length);
  sc_conn_request request = {&head, "", 0, false,
                             LOCAL_ADDRESS_THE_APP_DOES_NOT_LOOK_AT};
  const sc_conn_config* conn = sc_app_conn_config();
  got.destination =
    conn->choose_the_body_destination(conn->body_context, &request, &reply);
  switch(got.destination.place) {
    case SC_CONN_BODY_REFUSED:
      got.code = reply.head.code;
      pull_whole_reply(&reply, got.text, sizeof got.text);
      break;
    case SC_CONN_BODY_IN_MEMORY:
      conn->give_body_memory(
        conn->body_context,
        got.destination.memory_of_the_length_and_a_nul_or_null);
      break;
    case SC_CONN_BODY_TO_A_WRITER:
      break;
  }
  return got;
}

static chosen choose(const char* method, const char* target,
                     uint32_t content_length) {
  return choose_as_sent(method, target, g_token, content_length);
}

static const char* body_of_the_refusal(const chosen* got) {
  const char* body = strstr(got->text, "\r\n\r\n");
  return body != NULL ? body + 4 : "";
}

static bool has_touched_no_flash(void) {
  return g_ram.erase_calls == 0 && g_ram.program_calls == 0;
}

static answer finish_the_written_body(const sc_conn_body_writer* writer,
                                      const uint8_t* bytes, size_t length) {
  static sc_http_request head;
  static sc_api_reply reply;
  static answer got;
  memset(&reply, 0, sizeof reply);
  memset(&got, 0, sizeof got);
  fill_the_head(&head, "POST", "/setup/microcode", "scanner.local", g_token,
                (uint32_t)length);
  sc_conn_request request = {&head, "", 0, false,
                             LOCAL_ADDRESS_THE_APP_DOES_NOT_LOOK_AT};
  writer->add(writer->context, (const char*)bytes, length);
  writer->finish(writer->context, &request, &reply);
  got.result = SC_API_REPLIED;
  got.code = reply.head.code;
  pull_whole_reply(&reply, got.text, sizeof got.text);
  return got;
}

static const char* body_of(const answer* got) {
  const char* body = strstr(got->text, "\r\n\r\n");
  return body != NULL ? body + 4 : "";
}

static void claim_the_session(void) {
  answer got = route("POST", "/api/session", "");
  CHECK(got.code == 200);
  const char* key = "\"token\":\"";
  const char* at = strstr(body_of(&got), key);
  CHECK(at != NULL);
  if(at == NULL) return;
  at += strlen(key);
  size_t length = 0;
  while(
    at[length] != '\0' && at[length] != '"' && length + 1 < TOKEN_TEXT_BYTES)
    length++;
  memcpy(g_token, at, length);
  g_token[length] = '\0';
}

static void sleep_one_look(void) {
  struct timespec pause = {0, REAL_MS_PER_LOOK * NS_PER_MS};
  nanosleep(&pause, NULL);
}

static void poll_until_no_job(void) {
  for(uint32_t waited_ms = 0; waited_ms < REAL_MS_FOR_A_FAKE_TASK_AT_MOST;
      waited_ms += REAL_MS_PER_LOOK) {
    sc_app_poll(read_real_clock(NULL));
    if(sc_app_has_job() == false) return;
    sleep_one_look();
  }
  CHECK(sc_app_has_job() == false);
}

static bool is_task_done(void) {
  answer got = route("GET", "/api/tasks", "");
  return strstr(body_of(&got), "\"state\":\"done\"") != NULL;
}

static void wait_until_the_task_is_done_without_polling(void) {
  for(uint32_t waited_ms = 0; waited_ms < REAL_MS_FOR_A_FAKE_TASK_AT_MOST;
      waited_ms += REAL_MS_PER_LOOK) {
    if(is_task_done()) return;
    sleep_one_look();
  }
  CHECK(is_task_done());
}

static bool is_task_failed(void) {
  answer got = route("GET", "/api/tasks", "");
  return strstr(body_of(&got), "\"state\":\"failed\"") != NULL;
}

static void wait_until_the_task_failed_without_polling(void) {
  for(uint32_t waited_ms = 0; waited_ms < REAL_MS_FOR_A_FAKE_TASK_AT_MOST;
      waited_ms += REAL_MS_PER_LOOK) {
    if(is_task_failed()) return;
    sleep_one_look();
  }
  CHECK(is_task_failed());
}

static void test_lens_from_the_record(void) {
  prepare();
  store_record_before_the_start("focus.txt", GOOD_FOCUS_TEXT);
  start();
  CHECK(is_logged("focus.txt: this scanner's fit\n"));
  finish();
}

static void test_no_lens_record_uses_the_built_in_curve(void) {
  prepare();
  start();
  CHECK(is_logged("focus.txt: none; the built-in curve\n"));
  finish();
}

static void test_a_bad_lens_record_uses_the_built_in_curve(void) {
  prepare();
  store_record_before_the_start("focus.txt", "film = 1\n");
  start();
  CHECK(is_logged("; the built-in curve\n"));
  CHECK(is_logged("focus.txt: this scanner's fit") == false);
  finish();
}

static void test_corrupt_focus_map_is_set_aside_and_start_goes_on(void) {
  prepare();
  store_record_before_the_start("focusmap", "garbage");
  CHECK(sc_app_start(&g_config) == 0);
  CHECK(g_set_aside_count == 1);
  CHECK(strcmp(g_set_aside[0], "focusmap") == 0);
  CHECK(count_writes("focusmap") == 0);
  CHECK(
    is_logged("the focus map is corrupt (focusmap: the first line is not "
              "# focusmap 3): an empty one\n"));
  claim_the_session();
  answer got = route("GET", "/api/focusmap/status", "");
  CHECK(got.code == 200);
  CHECK(strstr(body_of(&got), "\"state\":\"corrupt\",\"records\":0") != NULL);
  finish();
}

static void test_a_loaded_focus_map_is_not_set_aside(void) {
  prepare();
  store_record_before_the_start("focusmap", FOCUSMAP_HEAD FOCUSMAP_LINE);
  start();
  CHECK(g_set_aside_count == 0);
  CHECK(is_logged("the focus map loaded\n"));
  finish();
}

static void test_focus_map_flushed_when_the_last_job_ends(void) {
  prepare();
  start();
  claim_the_session();
  CHECK(route("PUT", "/api/focusmap", FOCUSMAP_LINE).code == 200);
  CHECK(route("POST", "/api/tasks", PREVIEW_THEN_HOME).code == 202);
  poll_until_no_job();
  sc_app_poll(read_real_clock(NULL));
  CHECK(count_writes("focusmap") == 1);
  finish();
  CHECK(count_writes("focusmap") == 1);
}

static void check_redirect(const char* host, const char* target,
                           const char* location) {
  answer got = route_as_sent("GET", target, host, "", "", true);
  char want[REQUEST_PATH_BYTES];
  snprintf(want, sizeof want, "Location: %s\r\n", location);
  CHECK(got.result == SC_API_REPLIED);
  CHECK(got.code == 302);
  CHECK(strstr(got.text, want) != NULL);
}

static void check_refused(const char* host, const char* target,
                          const char* error_json) {
  answer got = route_as_sent("GET", target, host, "", "", true);
  CHECK(got.code == 400);
  CHECK(strcmp(body_of(&got), error_json) == 0);
  CHECK(strstr(got.text, "Location:") == NULL);
}

static void check_no_host(const char* host) {
  check_refused(host, "/a?b", ERROR_JSON(SC_APP_NO_HOST_ERROR));
}

static void check_port_80_location(const char* host, const char* location) {
  char out[REQUEST_PATH_BYTES];
  ft_err error;
  CHECK(sc_app_redirect_location(out, sizeof out, host, "/x?y", false,
                                 &error) == 0);
  CHECK(strcmp(out, location) == 0);
}

static void check_port_80_refused(const char* host, const char* target,
                                  size_t capacity, const char* reason) {
  char out[REQUEST_PATH_BYTES];
  ft_err error;
  CHECK(capacity <= sizeof out);
  CHECK(sc_app_redirect_location(out, capacity, host, target, false, &error) ==
        -1);
  CHECK(strcmp(error.message, reason) == 0);
}

static void test_plain_http_redirects_on_host(void) {
  prepare();
  start();
  check_redirect("scanner.local:8443", "/a?b",
                 "https://scanner.local:8443/a?b");
  check_redirect("", "/a?b", "https://" FALLBACK_HOST "/a?b");
  check_no_host("evil.example/x");
  check_no_host("a b");
  check_no_host("a\tb");
  check_no_host("evil.example\\x");
  check_no_host("scanner.local@evil.example");
  check_refused("scanner.local", "@evil.example",
                ERROR_JSON(SC_APP_NOT_A_PATH_ERROR));
  check_refused("scanner.local", ".evil.example/",
                ERROR_JSON(SC_APP_NOT_A_PATH_ERROR));
  static char target_too_long[SC_API_FIXED_MAX + 1];
  memset(target_too_long, 'a', sizeof target_too_long - 1);
  target_too_long[0] = '/';
  check_refused("scanner.local", target_too_long,
                ERROR_JSON(SC_APP_TOO_LONG_TO_REDIRECT_ERROR));
  check_port_80_location("scanner.local:80", "https://scanner.local/x?y");
  check_port_80_location("scanner.local", "https://scanner.local/x?y");
  check_port_80_location("", "https://" FALLBACK_HOST "/x?y");
  check_port_80_location("[::1]:80", "https://[::1]/x?y");
  check_port_80_refused("evil.example/x", "/x", REQUEST_PATH_BYTES,
                        SC_APP_NO_HOST_ERROR);
  check_port_80_refused("a b", "/x", REQUEST_PATH_BYTES, SC_APP_NO_HOST_ERROR);
  check_port_80_refused("scanner.local", "@evil.example", REQUEST_PATH_BYTES,
                        SC_APP_NOT_A_PATH_ERROR);
  check_port_80_refused("scanner.local", "/x", 8,
                        SC_APP_TOO_LONG_TO_REDIRECT_ERROR);
  finish();
}

static void test_an_empty_host_without_a_fallback_gets_400(void) {
  prepare();
  g_config.redirect_fallback_host = "";
  start();
  check_no_host("");
  finish();
}

static void test_microcode_route_is_exact(void) {
  prepare();
  start();
  answer got = route("GET", "/setup/microcode", "");
  CHECK(got.code == 200);
  CHECK(strncmp(body_of(&got), "{\"scanner\":", strlen("{\"scanner\":")) == 0);
  CHECK(route("GET", "/setup/microcode/x", "").code == 404);
  CHECK(choose("GET", "/setup/microcode", 0).destination.place ==
        SC_CONN_BODY_IN_MEMORY);
  chosen refused = choose("PUT", "/setup/microcode", 65536);
  CHECK(refused.code == 405);
  CHECK(strstr(body_of_the_refusal(&refused), "GET or POST only") != NULL);
  CHECK(route("PUT", "/setup/microcode", "").code == 405);
  refused = choose("POST", "/setup/microcode", 65536);
  CHECK(refused.code == 401);
  CHECK(strstr(body_of_the_refusal(&refused),
               "no token: claim the session first") != NULL);
  claim_the_session();
  refused = choose_as_sent("POST", "/setup/microcode", "beef", 65536);
  CHECK(refused.code == 403);
  CHECK(strstr(body_of_the_refusal(&refused), "not the controller") != NULL);
  refused = choose("POST", "/setup/microcode", 1000);
  CHECK(refused.code == 400);
  CHECK(strcmp(body_of_the_refusal(&refused),
               "{\"error\":\"size\",\"size\":1000}") == 0);
  CHECK(choose("POST", "/setup/microcode", 0).code == 400);
  CHECK(choose("POST", "/setup/microcode", 65537).code == 413);
  CHECK(has_touched_no_flash());
  finish();
}

static void test_microcode_send_takes_a_post_of_the_controller_only(void) {
  prepare();
  start();
  answer got = route("GET", "/setup/microcode/send", "");
  CHECK(got.code == 405);
  CHECK(strstr(body_of(&got), "POST only") != NULL);
  got = route("POST", "/setup/microcode/send", "");
  CHECK(got.code == 401);
  CHECK(strstr(body_of(&got), "no token: claim the session first") != NULL);
  claim_the_session();
  got = route("POST", "/setup/microcode/send", "");
  CHECK(got.code == 409);
  CHECK(strstr(body_of(&got), "no microcode is stored") != NULL);
  CHECK(route("POST", "/setup/microcode/send/x", "").code == 404);
  finish();
}

static void test_a_busy_upload_is_409_and_touches_no_flash(void) {
  prepare();
  start();
  claim_the_session();
  chosen first = choose("POST", "/setup/microcode", 65536);
  CHECK(first.destination.place == SC_CONN_BODY_TO_A_WRITER);
  chosen second = choose("POST", "/setup/microcode", 65536);
  CHECK(second.code == 409);
  CHECK(strstr(body_of_the_refusal(&second),
               "busy: another microcode upload is being stored") != NULL);
  CHECK(has_touched_no_flash());
  first.destination.writer.abandon(first.destination.writer.context);
  CHECK(has_touched_no_flash());
  CHECK(route("POST", "/api/tasks", PREVIEW_THEN_WAIT).code == 202);
  chosen during_a_task = choose("POST", "/setup/microcode", 65536);
  CHECK(during_a_task.code == 409);
  CHECK(strstr(body_of_the_refusal(&during_a_task),
               "busy: a task is queued or running") != NULL);
  CHECK(has_touched_no_flash());
  wait_until_the_task_is_done_without_polling();
  finish();
}

static void test_an_upload_is_written_to_flash_as_it_arrives(void) {
  static uint8_t unknown[65536];
  memset(unknown, 0x5A, sizeof unknown);
  prepare();
  start();
  claim_the_session();
  chosen upload = choose("POST", "/setup/microcode", 65536);
  CHECK(upload.destination.place == SC_CONN_BODY_TO_A_WRITER);
  answer got =
    finish_the_written_body(&upload.destination.writer, unknown, 4096);
  CHECK(got.code == 400);
  CHECK(strstr(body_of(&got), "{\"error\":\"size\",\"size\":4096}") != NULL);
  CHECK(g_ram.erase_calls == 1);
  upload = choose("POST", "/setup/microcode", 65536);
  got = finish_the_written_body(&upload.destination.writer, unknown,
                                sizeof unknown);
  CHECK(got.code == 422);
  CHECK(strstr(body_of(&got), "\"error\":\"unknown\"") != NULL);
  upload = choose("POST",
                  "/setup/microcode?unverified=I%20UNDERSTAND%20THE%20RISK%2C"
                  "%20CONTINUE%20UPLOADING%20UNVERIFIED%20SCANNER%20FIRMWARE",
                  65536);
  CHECK(upload.destination.place == SC_CONN_BODY_TO_A_WRITER);
  got = finish_the_written_body(&upload.destination.writer, unknown,
                                sizeof unknown);
  CHECK(got.code == 202);
  CHECK(strstr(body_of(&got), "\"verified\":false") != NULL);
  finish();
}

static void test_status_line_once_a_minute(void) {
  prepare();
  start();
  sc_app_poll(0);
  sc_app_poll(SC_APP_STATUS_LOG_PERIOD_MS - 1);
  CHECK(count_log_lines_starting("status: ") == 0);
  sc_app_poll(SC_APP_STATUS_LOG_PERIOD_MS);
  CHECK(count_log_lines_starting("status: ") == 1);
  CHECK(is_status_line_ending_with_the_fake_text());
  sc_app_poll(SC_APP_STATUS_LOG_PERIOD_MS + 1);
  CHECK(count_log_lines_starting("status: ") == 1);
  finish();
}

static void test_a_stall_logs_the_status_on_the_next_poll(void) {
  prepare();
  g_config.outputs_test_knobs.is_every_record_acked_at_once = false;
  start();
  claim_the_session();
  CHECK(route("POST", "/api/tasks", PREVIEW_THEN_WAIT).code == 202);
  wait_until_the_task_failed_without_polling();
  CHECK(count_log_lines_starting("status as the page fell behind: ") == 0);
  sc_app_poll(0);
  CHECK(is_logged("status as the page fell behind: " FAKE_STATUS_TEXT "\n"));
  sc_app_poll(1);
  CHECK(count_log_lines_starting("status as the page fell behind: ") == 1);
  finish();
}

static void test_stop_parks_and_flushes(void) {
  prepare();
  start();
  claim_the_session();
  CHECK(route("PUT", "/api/focusmap", FOCUSMAP_LINE).code == 200);
  CHECK(route("POST", "/api/tasks", PREVIEW_THEN_WAIT).code == 202);
  wait_until_the_task_is_done_without_polling();
  const char* fake_log_path = getenv("FTIO_FAKE_LOG");
  CHECK(fake_log_path != NULL);
  if(fake_log_path == NULL) return;
  FILE* emptied = fopen(fake_log_path, "w");
  CHECK(emptied != NULL);
  if(emptied != NULL) fclose(emptied);
  CHECK(count_writes("focusmap") == 0);
  CHECK(sc_app_stop() == 0);
  CHECK(count_writes("focusmap") == 1);
  CHECK(is_logged("stopping\n"));
  CHECK(is_logged("stopped\n"));
  static char commands[ANSWER_TEXT_BYTES];
  FILE* log = fopen(fake_log_path, "r");
  CHECK(log != NULL);
  if(log == NULL) return;
  size_t length = fread(commands, 1, sizeof commands - 1, log);
  commands[length] = '\0';
  fclose(log);
  CHECK(strstr(commands, PARK_SET_WINDOW_AS_LOGGED) != NULL);
}

static void test_body_limits_and_connection_settings(void) {
  prepare();
  start();
  const sc_conn_config* conn = sc_app_conn_config();
  CHECK(choose("PUT", "/api/focusmap", 16384).destination.place ==
        SC_CONN_BODY_IN_MEMORY);
  CHECK(choose("PUT", "/api/focusmap", 16385).code == 413);
  CHECK(choose("POST", "/setup/microcode/x", 16385).code == 413);
  CHECK(choose("GET", "/setup/microcode", 16385).code == 413);
  char got_reply[WEBSOCKET_REPLY_BYTES];
  char want_reply[WEBSOCKET_REPLY_BYTES];
  int32_t got_length =
    conn->websocket_reply(RFC_KEY, got_reply, sizeof got_reply);
  CHECK(got_length > 0);
  CHECK(got_length ==
        sc_ws_handshake_reply(RFC_KEY, want_reply, sizeof want_reply));
  CHECK(got_length > 0 &&
        memcmp(got_reply, want_reply, (size_t)got_length) == 0);
  CHECK(conn->idle_close_ms == SC_APP_KEPT_CONNECTION_IDLE_MS);
  finish();
}

static void test_focus_file_put_is_checked_then_stored(void) {
  prepare();
  start();
  claim_the_session();
  answer got = route("PUT", "/api/focus.txt", "film = 1\n");
  CHECK(got.code == 422);
  CHECK(count_writes("focus.txt") == 0);
  CHECK(route("PUT", "/api/focus.txt", GOOD_FOCUS_TEXT).code == 200);
  CHECK(count_writes("focus.txt") == 1);
  CHECK(route("PUT", "/api/dmax.txt", "1 2\n").code == 422);
  CHECK(count_writes("dmax.txt") == 0);
  finish();
}

static void test_setup_says_the_system_manages_the_network(void) {
  prepare();
  start();
  answer got = route("GET", "/setup/status", "");
  CHECK(got.code == 200);
  CHECK(strcmp(body_of(&got), "{\"state\":\"managed\"}") == 0);
  got = route("GET", "/api/status", "");
  CHECK(got.code == 200);
  finish();
}

static uint32_t g_hook_calls;

static void count_the_hook_call(void) {
  CHECK(is_logged("no microcode stored\n"));
  g_hook_calls++;
}

static void test_the_hook_runs_once_before_the_first_open(void) {
  prepare();
  g_hook_calls = 0;
  g_config.before_the_first_open_or_null = count_the_hook_call;
  start();
  CHECK(g_hook_calls == 1);
  finish();
}

static uint32_t network_order(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  uint8_t bytes[IPV4_BYTES] = {a, b, c, d};
  uint32_t address;
  memcpy(&address, bytes, sizeof address);
  return address;
}

static sc_machine_addresses the_machines_addresses(void) {
  sc_machine_addresses addresses;
  memset(&addresses, 0, sizeof addresses);
  sc_machine_addresses_set_host_name(&addresses, MACHINE_DNS_NAME);
  sc_machine_addresses_add_ipv4(&addresses, network_order(192, 0, 2, 10));
  return addresses;
}

static uint32_t new_certificates(void) {
  return count_log_lines_starting(NEW_CERTIFICATE_LOGGED) -
         g_certificates_logged_before_the_looks;
}

static void start_with_tls_naming_the_machine(void) {
  prepare();
  g_machine_addresses = the_machines_addresses();
  g_names_looks = 0;
  sc_tls_config tls;
  memset(&tls, 0, sizeof tls);
  tls.platform = &g_platform;
  tls.certificate_day_since_1970 = CERTIFICATE_DAY;
  sc_tls_names names;
  sc_machine_names_of(&g_machine_addresses, &names);
  CHECK(sc_tls_init(&tls, &names) == 0);
  start();
  sc_app_poll(NAMES_CLOCK_START_MS);
  g_certificates_logged_before_the_looks =
    count_log_lines_starting(NEW_CERTIFICATE_LOGGED);
}

static void test_a_names_change_remakes_the_certificate_at_the_next_look(void) {
  start_with_tls_naming_the_machine();
  uint32_t look_ms = NAMES_CLOCK_START_MS + SC_APP_NAMES_LOOK_PERIOD_MS;
  sc_app_poll(look_ms - 1);
  CHECK(g_names_looks == 0);
  sc_app_poll(look_ms);
  CHECK(g_names_looks == 1);
  CHECK(new_certificates() == 0);
  sc_machine_addresses_add_ipv4(&g_machine_addresses,
                                network_order(203, 0, 113, 5));
  look_ms += SC_APP_NAMES_LOOK_PERIOD_MS;
  sc_app_poll(look_ms - 1);
  CHECK(g_names_looks == 1);
  CHECK(new_certificates() == 0);
  sc_app_poll(look_ms);
  CHECK(g_names_looks == 2);
  CHECK(new_certificates() == 1);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED MACHINE_DNS_NAME
                  ", 192.0.2.10, 203.0.113.5\n"));
  look_ms += SC_APP_NAMES_LOOK_PERIOD_MS;
  sc_app_poll(look_ms);
  CHECK(g_names_looks == 3);
  CHECK(new_certificates() == 1);
  finish();
}

static const uint32_t SECONDS_TO_EACH_LOOK_WHILE_REMAKES_FAIL[] = {
  1, 2, 4, 8, 16, 32, 60, 60};

static void test_a_failed_remake_is_tried_again_later_and_later_up_to_a_minute(
  void) {
  start_with_tls_naming_the_machine();
  memset(&g_machine_addresses, 0, sizeof g_machine_addresses);
  uint32_t looked_ms = NAMES_CLOCK_START_MS;
  uint32_t looks = 0;
  for(size_t index = 0;
      index < sizeof SECONDS_TO_EACH_LOOK_WHILE_REMAKES_FAIL /
                sizeof SECONDS_TO_EACH_LOOK_WHILE_REMAKES_FAIL[0];
      index++) {
    uint32_t look_ms =
      looked_ms +
      SECONDS_TO_EACH_LOOK_WHILE_REMAKES_FAIL[index] * MS_PER_SECOND;
    sc_app_poll(look_ms - 1);
    CHECK(g_names_looks == looks);
    sc_app_poll(look_ms);
    CHECK(g_names_looks == ++looks);
    looked_ms = look_ms;
  }
  CHECK(count_log_lines_starting(REMAKE_FAILED_LOGGED) == 1);
  CHECK(new_certificates() == 0);
  g_machine_addresses = the_machines_addresses();
  sc_machine_addresses_add_ipv4(&g_machine_addresses,
                                network_order(203, 0, 113, 6));
  looked_ms += SC_APP_NAMES_LOOK_PERIOD_AFTER_FAILED_REMAKES_MAX_MS;
  sc_app_poll(looked_ms);
  CHECK(g_names_looks == ++looks);
  CHECK(new_certificates() == 1);
  sc_app_poll(looked_ms + SC_APP_NAMES_LOOK_PERIOD_MS);
  CHECK(g_names_looks == ++looks);
  CHECK(new_certificates() == 1);
  finish();
}

int main(void) {
  test_lens_from_the_record();
  test_no_lens_record_uses_the_built_in_curve();
  test_a_bad_lens_record_uses_the_built_in_curve();
  test_corrupt_focus_map_is_set_aside_and_start_goes_on();
  test_a_loaded_focus_map_is_not_set_aside();
  test_focus_map_flushed_when_the_last_job_ends();
  test_plain_http_redirects_on_host();
  test_an_empty_host_without_a_fallback_gets_400();
  test_microcode_route_is_exact();
  test_microcode_send_takes_a_post_of_the_controller_only();
  test_a_busy_upload_is_409_and_touches_no_flash();
  test_an_upload_is_written_to_flash_as_it_arrives();
  test_status_line_once_a_minute();
  test_a_stall_logs_the_status_on_the_next_poll();
  test_stop_parks_and_flushes();
  test_body_limits_and_connection_settings();
  test_focus_file_put_is_checked_then_stored();
  test_setup_says_the_system_manages_the_network();
  test_the_hook_runs_once_before_the_first_open();
  test_a_names_change_remakes_the_certificate_at_the_next_look();
  test_a_failed_remake_is_tried_again_later_and_later_up_to_a_minute();
  forget_every_record();
  return TEST_DONE();
}
