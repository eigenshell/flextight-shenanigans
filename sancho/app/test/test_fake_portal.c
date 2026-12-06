/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "flash_ram.h"
#include "sc_api_reply.h"
#include "sc_conn.h"
#include "sc_fake_portal.h"
#include "sc_http.h"
#include "sc_platform.h"
#include "test/ftest.h"

#define START_MS 5000
#define WHILE_SCANNING_MS 500
#define SCAN_DONE_MS 1000
#define JOIN_DONE_MS 1500
#define REPLY_BYTES 8192
#define LOG_BYTES 2048

typedef char the_test_flash_holds_the_portals_partition
  [FLASH_RAM_BYTES >= SC_FAKE_PORTAL_FLASH_BYTES ? 1 : -1];

static uint32_t g_now_ms;
static char g_log[LOG_BYTES];
static flash_ram g_ram;
static sc_flash g_flash;
static char g_reply_text[REPLY_BYTES];

static uint32_t read_the_test_clock(void* context) {
  (void)context;
  return g_now_ms;
}

static int32_t fill_counting_bytes(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  for(size_t i = 0; i < n; i++) bytes[i] = (uint8_t)i;
  return 0;
}

static void keep_the_line(void* context, const char* line) {
  (void)context;
  size_t used = strlen(g_log);
  snprintf(g_log + used, sizeof g_log - used, "%s\n", line);
}

static const sc_platform g_platform = {
  .now_ms = read_the_test_clock,
  .random = fill_counting_bytes,
  .log = keep_the_line,
};

static const sc_fake_portal_config g_config = {&g_platform, &g_flash};

static bool route(const char* method, const char* path, const char* body) {
  sc_http_request head;
  memset(&head, 0, sizeof head);
  head.method = method;
  head.raw_target = path;
  head.raw_query = "";
  head.host = "";
  snprintf(head.decoded_path, sizeof head.decoded_path, "%s", path);
  sc_conn_request request = {&head, body, strlen(body), false, 0};
  sc_api_reply reply;
  memset(&reply, 0, sizeof reply);
  memset(g_reply_text, 0, sizeof g_reply_text);
  if(sc_fake_portal_route(&request, &reply) == false) return false;
  size_t length = 0;
  for(;;) {
    int32_t pulled = sc_api_reply_pull(&reply, g_reply_text + length,
                                       sizeof g_reply_text - 1 - length);
    if(pulled == SC_API_PULL_DONE) break;
    CHECK(pulled > 0);
    length += (size_t)pulled;
  }
  sc_api_reply_end(&reply);
  return true;
}

static bool says(const char* text) {
  return strstr(g_reply_text, text) != NULL;
}

static void start_a_fresh_portal(void) {
  g_now_ms = START_MS;
  g_log[0] = '\0';
  flash_ram_init(&g_ram, &g_flash);
  CHECK(sc_fake_portal_start(&g_config) == 0);
}

static void test_answers_only_the_portals_paths(void) {
  start_a_fresh_portal();
  CHECK(route("GET", "/api/status", "") == false);
  CHECK(route("GET", "/setup/microcode", "") == false);
  CHECK(route("GET", "/setup", ""));
  CHECK(says("200"));
}

static void test_the_scan_shows_a_few_networks_then_all(void) {
  start_a_fresh_portal();
  CHECK(route("POST", "/setup/scan", ""));
  CHECK(says("202") && says("\"busy\":true"));
  g_now_ms = START_MS + WHILE_SCANNING_MS;
  CHECK(route("GET", "/setup/scan", ""));
  CHECK(says("\"busy\":true") && says("Neighbour 5G"));
  CHECK(says("OldRouter") == false);
  g_now_ms = START_MS + SCAN_DONE_MS;
  CHECK(route("GET", "/setup/scan", ""));
  CHECK(says("\"busy\":false") && says("OldRouter") && says("Faraway"));
}

static void join_then_read_the_status(const char* body) {
  start_a_fresh_portal();
  CHECK(route("POST", "/setup/join", body));
  g_now_ms = START_MS + JOIN_DONE_MS;
  CHECK(route("GET", "/setup/status", ""));
}

static void test_a_join_out_of_reach_fails_with_no_network(void) {
  join_then_read_the_status("{\"ssid\":\"Faraway\",\"psk\":\"secret123\"}");
  CHECK(says("\"reason\":\"no_network\""));
  CHECK(strstr(g_log, "setup joins \"Faraway\"") != NULL);
}

static void test_a_wrong_password_fails_with_password(void) {
  join_then_read_the_status("{\"ssid\":\"Home\",\"psk\":\"wrong-one\"}");
  CHECK(says("\"reason\":\"password\""));
}

static void test_a_good_join_gets_the_scripted_address(void) {
  join_then_read_the_status("{\"ssid\":\"Home\",\"psk\":\"secret123\"}");
  CHECK(says("\"reason\":null") && says("\"device\":\"Scanner-C0DE\""));
  CHECK(says("\"ip\":null") == false && says("\"url\":\"https://"));
}

int main(void) {
  test_answers_only_the_portals_paths();
  test_the_scan_shows_a_few_networks_then_all();
  test_a_join_out_of_reach_fails_with_no_network();
  test_a_wrong_password_fails_with_password();
  test_a_good_join_gets_the_scripted_address();
  return TEST_DONE();
}
