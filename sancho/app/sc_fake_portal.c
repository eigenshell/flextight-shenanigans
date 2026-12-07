/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_fake_portal.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_api_reply.h"
#include "sc_app.h"
#include "sc_config.h"
#include "sc_conn.h"
#include "sc_flash.h"
#include "sc_http.h"
#include "sc_platform.h"
#include "sc_portal.h"
#include "sc_setup.h"

#define SCRIPTED_SCAN_MS 1000
#define SCRIPTED_JOIN_MS 1500
#define NETWORKS_SHOWN_WHILE_SCANNING 3
#define SCRIPTED_COUNT (sizeof scripted / sizeof scripted[0])
#define SSID_THAT_IS_OUT_OF_REACH "Faraway"
#define PASSWORD_START_THAT_IS_WRONG "wrong"
#define LOG_LINE_BYTES 128
#define MADE_UP_FINGERPRINT \
  "5ac0de005ac0de005ac0de005ac0de005ac0de005ac0de005ac0de005ac0de00"

typedef char a_body_within_the_apps_cap_fits_uint32_t
  [SC_APP_MICROCODE_BODY_MAX_BYTES <= UINT32_MAX ? 1 : -1];

static const struct {
  const char* ssid;
  int16_t rssi;
  sc_setup_auth auth;
} scripted[] = {
  {"Home", -48, SC_SETUP_AUTH_WPA2},
  {"Neighbour 5G", -61, SC_SETUP_AUTH_WPA3},
  {"", -52, SC_SETUP_AUTH_WPA2},
  {"Caf\xc3\xa9 Libre", -67, SC_SETUP_AUTH_OPEN},
  {"Home", -71, SC_SETUP_AUTH_WPA2},
  {"OldRouter", -80, SC_SETUP_AUTH_WPA},
  {SSID_THAT_IS_OUT_OF_REACH, -89, SC_SETUP_AUTH_WPA2},
};

typedef char scripted_count_fits_int32[SCRIPTED_COUNT <= INT32_MAX ? 1 : -1];

static const uint8_t ADDRESS_A_SCRIPTED_JOIN_GETS[4] = {192, 168, 1, 77};

static const char* const PORTAL_PATHS[] = {
  "/setup", "/setup/scan", "/setup/join", "/setup/status", "/setup/done"};

static const char* const
  HOST_THE_FAKE_ANSWERS_AS_SO_NO_REQUEST_IS_A_CAPTIVE_PROBE =
    SC_SETUP_AP_ADDRESS;

typedef struct scripted_radio {
  bool has_scanned;
  uint32_t scan_started_ms;
  bool has_joined;
  uint32_t join_started_ms;
  sc_setup_join outcome;
  sc_setup_reason reason;
} scripted_radio;

static const sc_fake_portal_config* g_config;
static scripted_radio g_radio_state;
static sc_setup g_setup;

static uint32_t now_ms(void) {
  const sc_platform* platform = g_config->platform;
  return platform->now_ms(platform->context);
}

static void log_line(const char* line) {
  const sc_platform* platform = g_config->platform;
  platform->log(platform->context, line);
}

static int32_t scripted_scan_start(void* ctx) {
  scripted_radio* radio = ctx;
  radio->has_scanned = true;
  radio->scan_started_ms = now_ms();
  return 0;
}

static int32_t scripted_scan_results(void* ctx, sc_setup_network* out,
                                     uint32_t capacity, bool* is_busy) {
  scripted_radio* radio = ctx;
  *is_busy = false;
  if(radio->has_scanned == false) return 0;
  uint32_t count = SCRIPTED_COUNT;
  if(now_ms() - radio->scan_started_ms < SCRIPTED_SCAN_MS) {
    *is_busy = true;
    count = NETWORKS_SHOWN_WHILE_SCANNING;
  }
  if(count > capacity) count = capacity;
  for(uint32_t i = 0; i < count; i++) {
    memset(&out[i], 0, sizeof out[i]);
    snprintf(out[i].ssid, sizeof out[i].ssid, "%s", scripted[i].ssid);
    out[i].rssi_dbm = scripted[i].rssi;
    out[i].auth = scripted[i].auth;
  }
  return (int32_t)count;
}

static bool starts_with(const char* text, const char* start) {
  return strncmp(text, start, strlen(start)) == 0;
}

static int32_t scripted_join_start(void* ctx, const char* ssid,
                                   const char* psk) {
  scripted_radio* radio = ctx;
  radio->has_joined = true;
  radio->join_started_ms = now_ms();
  radio->outcome = SC_SETUP_JOIN_CONNECTED;
  radio->reason = SC_SETUP_REASON_NONE;
  if(strcmp(ssid, SSID_THAT_IS_OUT_OF_REACH) == 0) {
    radio->outcome = SC_SETUP_JOIN_FAILED;
    radio->reason = SC_SETUP_REASON_NO_NETWORK;
  }
  if(starts_with(psk, PASSWORD_START_THAT_IS_WRONG)) {
    radio->outcome = SC_SETUP_JOIN_FAILED;
    radio->reason = SC_SETUP_REASON_PASSWORD;
  }
  char line[LOG_LINE_BYTES];
  snprintf(line, sizeof line, "setup joins \"%s\"", ssid);
  log_line(line);
  return 0;
}

static sc_setup_join scripted_join_poll(void* ctx, sc_setup_reason* reason,
                                        uint8_t ipv4[4]) {
  scripted_radio* radio = ctx;
  if(radio->has_joined == false) return SC_SETUP_JOIN_BUSY;
  if(now_ms() - radio->join_started_ms < SCRIPTED_JOIN_MS)
    return SC_SETUP_JOIN_BUSY;
  *reason = radio->reason;
  memcpy(ipv4, ADDRESS_A_SCRIPTED_JOIN_GETS,
         sizeof ADDRESS_A_SCRIPTED_JOIN_GETS);
  return radio->outcome;
}

static void scripted_ap_close(void* ctx) {
  (void)ctx;
  log_line("setup AP closed (the Pico stops its AP here)");
}

static int32_t scripted_fill_random(void* ctx, uint8_t* out, uint32_t length) {
  (void)ctx;
  const sc_platform* platform = g_config->platform;
  return platform->random(platform->context, out, length);
}

static const sc_setup_radio g_radio = {
  scripted_scan_start, scripted_scan_results, scripted_join_start,
  scripted_join_poll,  scripted_ap_close,     scripted_fill_random,
  &g_radio_state,
};

static const sc_setup_device g_self_flashed_device = {
  "C0DE",
  "Scanner-C0DE",
  SC_SETUP_SELF_FLASHED,
  MADE_UP_FINGERPRINT,
};

int32_t sc_fake_portal_start(
  const sc_fake_portal_config* config_outliving_the_portal) {
  g_config = config_outliving_the_portal;
  memset(&g_radio_state, 0, sizeof g_radio_state);
  if(sc_setup_init(&g_setup, g_config->flash, &g_radio,
                   &g_self_flashed_device) != 0)
    return -1;
  const sc_config* saved = sc_setup_saved_config(&g_setup);
  if(saved != NULL) {
    char line[LOG_LINE_BYTES];
    snprintf(line, sizeof line, "setup record has %" PRIu32 " networks",
             saved->network_count);
    log_line(line);
  }
  return 0;
}

static bool is_portal_path(const char* path) {
  for(size_t i = 0; i < sizeof PORTAL_PATHS / sizeof PORTAL_PATHS[0]; i++) {
    if(strcmp(path, PORTAL_PATHS[i]) == 0) return true;
  }
  return false;
}

static uint32_t length_of_a_body_within_the_apps_cap(size_t length) {
  return (uint32_t)length;
}

bool sc_fake_portal_route(const sc_conn_request* request, sc_api_reply* reply) {
  const sc_http_request* head = request->head;
  if(is_portal_path(head->decoded_path) == false) return false;
  sc_setup_poll(&g_setup, now_ms());
  sc_setup_reply answer;
  sc_setup_handle(&g_setup, head->method,
                  HOST_THE_FAKE_ANSWERS_AS_SO_NO_REQUEST_IS_A_CAPTIVE_PROBE,
                  head->decoded_path, request->body,
                  length_of_a_body_within_the_apps_cap(request->body_length),
                  &answer);
  sc_portal_reply_from_setup(reply, &answer);
  return true;
}

sc_api_route_result sc_fake_portal_extra_route(void* unused_context,
                                               const sc_conn_request* request,
                                               sc_api_reply* reply) {
  (void)unused_context;
  sc_fake_portal_route(request, reply);
  return SC_API_REPLIED;
}
