/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_focus.h"
#include "fuzz_require.h"
#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_data.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_queue.h"

#define FIRST_RUN_BOOT_ID 7
#define CONTROLLER_ALIVE_MS 30000
#define SOCKET_PING_MS 1000
#define PULLS_PER_CHUNK_MAX 64
#define RECORD_BYTES 3000
#define CHUNK_HEADER_BYTES 2
#define SMALL_PULL SC_API_SOCKET_PULL_MIN
#define LARGE_PULL 4096
#define REPLY_PULL 4096
#define SESSION_TOKEN "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf"
#define TASK_JSON                                                            \
  "{\"strip\":\"a\",\"kind\":\"scan\",\"name\":\"w01\",\"window\":{\"x\":"   \
  "5000,\"y\":5000,\"w\":2000,\"h\":1000,\"ppi\":1000,\"bin\":0},\"focus\":" \
  "{\"offset\":0},\"frames\":[3,4],\"then\":\"home\",\"holder\":\"24x217\"}"

static uint32_t g_now_ms;
static sc_api g_api;
static sc_queue g_queue;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_events g_events;
static sc_data g_data;
static sc_api_reply g_reply;
static char g_reply_bytes[REPLY_PULL];
static uint8_t g_pulled[LARGE_PULL];
static uint8_t g_record[RECORD_BYTES];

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
  (void)line;
}

static int32_t fake_store(void* context, const char* name, const char* bytes,
                          size_t n) {
  (void)context;
  (void)name;
  (void)bytes;
  (void)n;
  return 0;
}

static void fake_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  sc_api_reply_bytes(reply, 200, "text/plain", "no-store", name, strlen(name));
}

static void fake_page(void* context, sc_api_reply* reply, const char* name,
                      const char* if_none_match) {
  (void)context;
  (void)if_none_match;
  sc_api_reply_bytes(reply, 200, "text/html", "no-cache", name, strlen(name));
}

static int32_t keep_nothing(void* context, const char* text, size_t length) {
  (void)context;
  (void)text;
  (void)length;
  return 0;
}

static const sc_platform FAKE_PLATFORM = {
  .now_ms = fake_now,
  .random = fake_random,
  .log = fake_log,
  .store_write_atomically = fake_store,
  .reply_record_no_store_or_404 = fake_record,
  .reply_page_or_404 = fake_page,
};

static void drain_reply(void) {
  while(sc_api_reply_pull(&g_reply, g_reply_bytes, sizeof g_reply_bytes) > 0) {
  }
}

static void route(const char* method, const char* path, const char* token,
                  const char* body) {
  sc_api_request request = {method, path,  "",   token,       "",
                            "",     false, body, strlen(body)};
  memset(&g_reply, 0, sizeof g_reply);
  if(sc_api_route(&g_api, &request, &g_reply) == SC_API_REPLIED) drain_reply();
}

static void start_api_with_a_session_a_task_and_its_data(void) {
  sc_queue_config queue_config;
  memset(&queue_config, 0, sizeof queue_config);
  queue_config.lens = &ft_lens_default;
  queue_config.lamp = 255;
  queue_config.ledger = &g_ledger;
  sc_ledger_init(&g_ledger, FIRST_RUN_BOOT_ID);
  sc_queue_init(&g_queue, &queue_config);
  sc_focusmap_init(&g_focusmap, keep_nothing, NULL);
  sc_events_init(&g_events, FIRST_RUN_BOOT_ID);
  sc_data_init(&g_data);
  sc_api_config config;
  memset(&config, 0, sizeof config);
  config.queue = &g_queue;
  config.ledger = &g_ledger;
  config.focusmap = &g_focusmap;
  config.events = &g_events;
  config.platform = &FAKE_PLATFORM;
  config.controller_alive_ms = CONTROLLER_ALIVE_MS;
  config.version = "fuzz";
  config.data_ring = &g_data;
  config.data_socket_ping_ms = SOCKET_PING_MS;
  g_now_ms = 5000;
  sc_api_init(&g_api, &config);
  route("POST", "/api/session", "", "");
  route("POST", "/api/tasks", SESSION_TOKEN, TASK_JSON);
  for(size_t i = 0; i < sizeof g_record; i++) g_record[i] = (uint8_t)i;
  if(sc_data_begin(&g_data, 1, NULL) == 0) {
    sc_data_push(&g_data, 1, SC_DATA_HEADER, g_record, sizeof g_record, NULL);
  }
}

static void stop_api(void) {
  sc_data_destroy(&g_data);
  sc_focusmap_destroy(&g_focusmap);
  sc_queue_destroy(&g_queue);
  sc_ledger_destroy(&g_ledger);
}

static void pull_until_quiet_or_closed(sc_api_socket* socket, size_t room) {
  for(int i = 0; i < PULLS_PER_CHUNK_MAX; i++) {
    int32_t n = sc_api_socket_pull(socket, g_pulled, room);
    fuzz_require(n >= -1, "a pull is -1 (closed), 0 (quiet) or a byte count");
    fuzz_require(n <= (int32_t)room, "a pull never writes past its room");
    if(n <= 0) return;
  }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size < CHUNK_HEADER_BYTES) return 0;
  size_t chunk_bytes = data[0] > 0 ? data[0] : size;
  uint32_t ms_between_chunks = data[1];
  size_t room = (data[1] & 1) != 0 ? LARGE_PULL : SMALL_PULL;
  const uint8_t* bytes = data + CHUNK_HEADER_BYTES;
  size_t length = size - CHUNK_HEADER_BYTES;
  start_api_with_a_session_a_task_and_its_data();
  sc_api_socket* socket = sc_api_socket_open(&g_api);
  fuzz_require(socket != NULL, "a fresh api has a data socket free");
  size_t at = 0;
  while(at < length) {
    size_t piece = length - at < chunk_bytes ? length - at : chunk_bytes;
    sc_api_socket_received(socket, bytes + at, piece);
    at += piece;
    g_now_ms += ms_between_chunks;
    pull_until_quiet_or_closed(socket, room);
  }
  sc_api_socket_end(socket);
  stop_api();
  return 0;
}
