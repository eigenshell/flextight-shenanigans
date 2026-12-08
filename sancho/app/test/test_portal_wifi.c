/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "flash_ram.h"
#include "sc_api_reply.h"
#include "sc_config.h"
#include "sc_conn.h"
#include "sc_http.h"
#include "sc_platform.h"
#include "sc_portal.h"
#include "sc_setup.h"
#include "test/ftest.h"

#define START_MS 5000
#define REPLY_BYTES 8192
#define LOG_BYTES 2048
#define SSID_BYTES 64

typedef struct radio_script {
  sc_setup_join station;
  uint32_t join_starts;
  char last_joined_ssid[SSID_BYTES];
  uint32_t ap_opens;
  uint32_t ap_closes;
} radio_script;

static uint32_t g_now_ms;
static char g_log[LOG_BYTES];
static flash_ram g_ram;
static sc_flash g_flash;
static radio_script g_script;
static sc_portal_wifi g_wifi;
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

static int32_t scan_start(void* ctx) {
  (void)ctx;
  return 0;
}

static int32_t scan_results(void* ctx, sc_setup_network* out, uint32_t capacity,
                            bool* is_busy) {
  (void)ctx;
  (void)out;
  (void)capacity;
  *is_busy = false;
  return 0;
}

static int32_t join_start(void* ctx, const char* ssid, const char* psk) {
  radio_script* script = ctx;
  (void)psk;
  script->join_starts++;
  snprintf(script->last_joined_ssid, sizeof script->last_joined_ssid, "%s",
           ssid);
  script->station = SC_SETUP_JOIN_BUSY;
  return 0;
}

static sc_setup_join join_poll(void* ctx, sc_setup_reason* reason,
                               uint8_t ipv4[4]) {
  radio_script* script = ctx;
  static const uint8_t address[4] = {192, 0, 2, 7};
  *reason = SC_SETUP_REASON_NO_NETWORK;
  memcpy(ipv4, address, sizeof address);
  return script->station;
}

static void ap_close(void* ctx) {
  radio_script* script = ctx;
  script->ap_closes++;
}

static void ap_open(void* ctx) {
  radio_script* script = ctx;
  script->ap_opens++;
}

static int32_t fill_random(void* ctx, uint8_t* out, uint32_t length) {
  (void)ctx;
  return fill_counting_bytes(NULL, out, length);
}

static void save_two_networks(void) {
  sc_config config;
  memset(&config, 0, sizeof config);
  CHECK(sc_config_add_network(&config, "Second", "password2") == 0);
  CHECK(sc_config_add_network(&config, "First", "password1") == 0);
  CHECK(sc_config_save(&g_flash, &config) == 0);
}

static void start_with_a_radio(bool has_saved_networks) {
  g_now_ms = START_MS;
  g_log[0] = '\0';
  memset(&g_script, 0, sizeof g_script);
  g_script.station = SC_SETUP_JOIN_FAILED;
  flash_ram_init(&g_ram, &g_flash);
  if(has_saved_networks) save_two_networks();
  memset(&g_wifi, 0, sizeof g_wifi);
  g_wifi.radio =
    (sc_setup_radio){scan_start, scan_results, join_start, join_poll,
                     ap_close,   fill_random,  &g_script};
  g_wifi.ap_open = ap_open;
  g_wifi.saved_networks = &g_flash;
  memcpy(g_wifi.device.ap_ssid, "Scanner-1A2B", sizeof "Scanner-1A2B");
  g_wifi.platform = &g_platform;
  CHECK(sc_portal_start(&g_wifi) == 0);
}

static void poll_at(uint32_t now_ms) {
  g_now_ms = now_ms;
  sc_portal_poll(now_ms);
}

static bool route(const char* method, const char* path, const char* body) {
  sc_http_request head;
  memset(&head, 0, sizeof head);
  head.method = method;
  head.raw_target = path;
  head.raw_query = "";
  head.host = "scanner.local";
  snprintf(head.decoded_path, sizeof head.decoded_path, "%s", path);
  sc_conn_request request = {&head, body, strlen(body), false, 0};
  sc_api_reply reply;
  memset(&reply, 0, sizeof reply);
  memset(g_reply_text, 0, sizeof g_reply_text);
  if(sc_portal_route(&request, &reply) == false) return false;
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

static bool logged(const char* text) { return strstr(g_log, text) != NULL; }

static void test_without_a_radio_the_portal_says_the_system_manages_it(void) {
  sc_portal_stop();
  CHECK(route("GET", "/api/status", "") == false);
  CHECK(route("GET", "/setup/microcode", "") == false);
  CHECK(route("GET", "/setup", ""));
  CHECK(says("200") && says("Content-Encoding: gzip"));
  CHECK(route("GET", "/setup/status", ""));
  CHECK(says("200") && says("{\"state\":\"managed\"}"));
  CHECK(route("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}"));
  CHECK(says("409") && says(SC_SETUP_MANAGED_BY_THE_SYSTEM_MESSAGE));
  CHECK(route("POST", "/setup/scan", ""));
  CHECK(says("409"));
}

static void test_with_no_saved_network_the_ap_opens_and_answers(void) {
  start_with_a_radio(false);
  CHECK(g_script.ap_opens == 1);
  CHECK(logged("no saved network"));
  CHECK(route("GET", "/setup/status", ""));
  CHECK(says("200") && says("\"state\":\"idle\""));
  CHECK(says("\"device\":\"Scanner-1A2B\""));
  CHECK(route("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}"));
  CHECK(says("202") && g_script.join_starts == 1);
}

static void test_with_the_ap_closed_https_leaves_setup_to_the_api(void) {
  start_with_a_radio(true);
  CHECK(g_script.ap_opens == 0);
  CHECK(route("GET", "/setup", "") == false);
}

static void test_saved_networks_are_joined_in_turn(void) {
  start_with_a_radio(true);
  CHECK(g_script.join_starts == 1);
  CHECK(strcmp(g_script.last_joined_ssid, "First") == 0);
  poll_at(START_MS + SC_PORTAL_POLL_PERIOD_MS);
  CHECK(g_script.join_starts == 1);
  g_script.station = SC_SETUP_JOIN_FAILED;
  poll_at(START_MS + 2 * SC_PORTAL_POLL_PERIOD_MS);
  CHECK(g_script.join_starts == 2);
  CHECK(strcmp(g_script.last_joined_ssid, "Second") == 0);
}

static void test_when_none_is_reachable_a_recovery_ap_opens_then_closes(void) {
  start_with_a_radio(true);
  g_script.station = SC_SETUP_JOIN_FAILED;
  poll_at(START_MS + SC_PORTAL_POLL_PERIOD_MS);
  g_script.station = SC_SETUP_JOIN_FAILED;
  uint32_t round_end_ms = START_MS + 2 * SC_PORTAL_POLL_PERIOD_MS;
  poll_at(round_end_ms);
  CHECK(g_script.ap_opens == 1);
  CHECK(logged("no saved network reachable"));
  CHECK(route("GET", "/setup/status", ""));
  poll_at(round_end_ms + SC_PORTAL_POLL_PERIOD_MS);
  CHECK(g_script.join_starts == 2);
  poll_at(round_end_ms + SC_PORTAL_SAVED_NETWORKS_RETRY_PAUSE_WITH_AP_OPEN_MS);
  CHECK(g_script.join_starts == 3);
  g_script.station = SC_SETUP_JOIN_CONNECTED;
  poll_at(round_end_ms +
          SC_PORTAL_SAVED_NETWORKS_RETRY_PAUSE_WITH_AP_OPEN_MS +
          SC_PORTAL_POLL_PERIOD_MS);
  CHECK(g_script.ap_closes == 1);
  CHECK(route("GET", "/setup", "") == false);
}

static void test_forgetting_the_networks_opens_the_ap(void) {
  start_with_a_radio(true);
  CHECK(sc_portal_forget_the_networks() == 0);
  CHECK(g_script.ap_opens == 1);
  sc_config config;
  CHECK(sc_config_load(&g_flash, &config) != SC_CONFIG_FOUND);
  CHECK(route("GET", "/setup/status", ""));
  CHECK(says("\"state\":\"idle\""));
}

int main(void) {
  test_without_a_radio_the_portal_says_the_system_manages_it();
  test_with_no_saved_network_the_ap_opens_and_answers();
  test_with_the_ap_closed_https_leaves_setup_to_the_api();
  test_saved_networks_are_joined_in_turn();
  test_when_none_is_reachable_a_recovery_ap_opens_then_closes();
  test_forgetting_the_networks_opens_the_ap();
  sc_portal_stop();
  return TEST_DONE();
}
