/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_portal.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"
#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_app.h"
#include "sc_config.h"
#include "sc_conn.h"
#include "sc_http.h"
#include "sc_setup.h"

#define BAD_REDIRECT_CODE 400
#define OUT_OF_MEMORY_CODE 503
#define IS_THE_PORT_KEPT false
#define LOG_LINE_BYTES 128

typedef char setup_body_fits_uint32_t[SC_SETUP_BODY_MAX <= UINT32_MAX ? 1 : -1];

static const uint8_t AP_ADDRESS_BYTES[4] = SC_SETUP_AP_ADDRESS_BYTES;

static const char* const PORTAL_PATHS[] = {
  "/setup", "/setup/scan", "/setup/join", "/setup/status", "/setup/done"};

typedef struct portal_state {
  const sc_portal_wifi* wifi_or_null_when_the_system_joins;
  sc_setup_radio radio_seen_by_setup;
  sc_setup* setup_or_null;
  bool is_setup_ready;
  bool is_ap_open;
  bool is_ap_opened_for_recovery;
  bool is_portal_driving;
  uint32_t portal_request_ms;
  uint32_t next_saved_network_index;
  bool is_pausing;
  uint32_t pause_started_ms;
  bool has_polled;
  uint32_t last_poll_ms;
} portal_state;

static portal_state g_portal;

static const sc_portal_wifi* the_wifi(void) {
  return g_portal.wifi_or_null_when_the_system_joins;
}

static uint32_t read_the_clock_ms(void) {
  const sc_platform* platform = the_wifi()->platform;
  return platform->now_ms(platform->context);
}

static void log_line(const char* line) {
  const sc_platform* platform = the_wifi()->platform;
  platform->log(platform->context, line);
}

static uint32_t the_ap_address_network_order(void) {
  uint32_t address;
  memcpy(&address, AP_ADDRESS_BYTES, sizeof address);
  return address;
}

static void note_that_the_portal_drives(void) {
  g_portal.is_portal_driving = true;
  g_portal.portal_request_ms = read_the_clock_ms();
}

static void open_the_ap(bool is_recovery) {
  const sc_portal_wifi* wifi = the_wifi();
  if(g_portal.is_ap_open) return;
  g_portal.is_setup_ready =
    sc_setup_init(g_portal.setup_or_null, wifi->saved_networks,
                  &g_portal.radio_seen_by_setup, &wifi->device) == 0;
  if(g_portal.is_setup_ready == false) {
    log_line("Wi-Fi: no place to save networks, the setup AP stays closed");
    return;
  }
  wifi->ap_open(wifi->radio.ctx);
  g_portal.is_ap_open = true;
  g_portal.is_ap_opened_for_recovery = is_recovery;
  g_portal.is_portal_driving = false;
}

static void close_the_ap(void) {
  const sc_portal_wifi* wifi = the_wifi();
  if(g_portal.is_ap_open == false) return;
  wifi->radio.ap_close(wifi->radio.ctx);
  g_portal.is_ap_open = false;
  g_portal.is_ap_opened_for_recovery = false;
  g_portal.is_portal_driving = false;
}

static int32_t start_a_scan_the_portal_asked_for(void* unused_ctx) {
  (void)unused_ctx;
  const sc_setup_radio* radio = &the_wifi()->radio;
  note_that_the_portal_drives();
  return radio->scan_start(radio->ctx);
}

static int32_t read_the_scan(void* unused_ctx, sc_setup_network* out,
                             uint32_t capacity, bool* is_still_scanning) {
  (void)unused_ctx;
  const sc_setup_radio* radio = &the_wifi()->radio;
  return radio->scan_results(radio->ctx, out, capacity, is_still_scanning);
}

static int32_t start_a_join_the_portal_asked_for(void* unused_ctx,
                                                 const char* ssid,
                                                 const char* psk) {
  (void)unused_ctx;
  const sc_setup_radio* radio = &the_wifi()->radio;
  note_that_the_portal_drives();
  return radio->join_start(radio->ctx, ssid, psk);
}

static sc_setup_join look_at_the_join(void* unused_ctx,
                                      sc_setup_reason* reason_when_failed,
                                      uint8_t ipv4_when_connected[4]) {
  (void)unused_ctx;
  const sc_setup_radio* radio = &the_wifi()->radio;
  return radio->join_poll(radio->ctx, reason_when_failed, ipv4_when_connected);
}

static void close_the_ap_once_setup_is_done(void* unused_ctx) {
  (void)unused_ctx;
  close_the_ap();
}

static int32_t fill_random_bytes(void* unused_ctx, uint8_t* out,
                                 uint32_t length) {
  (void)unused_ctx;
  const sc_setup_radio* radio = &the_wifi()->radio;
  return radio->fill_random(radio->ctx, out, length);
}

static sc_setup_join look_at_the_station(void) {
  const sc_setup_radio* radio = &the_wifi()->radio;
  sc_setup_reason reason = SC_SETUP_REASON_NONE;
  uint8_t ipv4[4] = {0, 0, 0, 0};
  return radio->join_poll(radio->ctx, &reason, ipv4);
}

static bool is_waiting_for_a_quiet_portal(uint32_t now_ms) {
  if(g_portal.is_portal_driving == false) return false;
  if(g_portal.is_ap_opened_for_recovery == false) return true;
  if(now_ms - g_portal.portal_request_ms < SC_PORTAL_RECOVERY_QUIET_MS)
    return true;
  g_portal.is_portal_driving = false;
  return false;
}

static bool is_pausing_between_rounds(uint32_t now_ms) {
  if(g_portal.is_pausing == false) return false;
  uint32_t pause_ms = g_portal.is_ap_open
                        ? SC_PORTAL_SAVED_NETWORKS_RETRY_PAUSE_WITH_AP_OPEN_MS
                        : SC_PORTAL_SAVED_NETWORKS_RETRY_PAUSE_MS;
  if(now_ms - g_portal.pause_started_ms < pause_ms) return true;
  g_portal.is_pausing = false;
  return false;
}

static void join_the_saved_networks_in_turn(uint32_t now_ms) {
  if(g_portal.is_setup_ready == false) return;
  if(sc_setup_has_network(g_portal.setup_or_null) == false) return;
  if(is_waiting_for_a_quiet_portal(now_ms)) return;
  switch(look_at_the_station()) {
    case SC_SETUP_JOIN_CONNECTED:
      if(g_portal.is_ap_open && g_portal.is_ap_opened_for_recovery)
        close_the_ap();
      g_portal.next_saved_network_index = 0;
      g_portal.is_pausing = false;
      return;
    case SC_SETUP_JOIN_BUSY:
      return;
    case SC_SETUP_JOIN_FAILED:
      break;
  }
  if(is_pausing_between_rounds(now_ms)) return;
  const sc_config* config = sc_setup_saved_config(g_portal.setup_or_null);
  if(g_portal.next_saved_network_index >= config->network_count) {
    if(g_portal.is_ap_open == false) {
      log_line("Wi-Fi: no saved network reachable, opening the setup AP");
      open_the_ap(true);
    }
    g_portal.next_saved_network_index = 0;
    g_portal.is_pausing = true;
    g_portal.pause_started_ms = now_ms;
    return;
  }
  sc_config_network network_copied_as_the_join_may_reload_the_record =
    config->networks[g_portal.next_saved_network_index];
  g_portal.next_saved_network_index++;
  const sc_setup_radio* radio = &the_wifi()->radio;
  radio->join_start(radio->ctx,
                    network_copied_as_the_join_may_reload_the_record.ssid,
                    network_copied_as_the_join_may_reload_the_record.psk);
  memset(&network_copied_as_the_join_may_reload_the_record, 0,
         sizeof network_copied_as_the_join_may_reload_the_record);
}

static void step(uint32_t now_ms) {
  if(g_portal.is_setup_ready) sc_setup_poll(g_portal.setup_or_null, now_ms);
  join_the_saved_networks_in_turn(now_ms);
}

void sc_portal_stop(void) {
  free(g_portal.setup_or_null);
  memset(&g_portal, 0, sizeof g_portal);
}

int32_t sc_portal_start(const sc_portal_wifi* wifi) {
  if(wifi == NULL || wifi->ap_open == NULL || wifi->platform == NULL) return -1;
  sc_portal_stop();
  g_portal.setup_or_null = malloc(sizeof(sc_setup));
  if(g_portal.setup_or_null == NULL) return -1;
  g_portal.wifi_or_null_when_the_system_joins = wifi;
  g_portal.radio_seen_by_setup = (sc_setup_radio){
    start_a_scan_the_portal_asked_for,
    read_the_scan,
    start_a_join_the_portal_asked_for,
    look_at_the_join,
    close_the_ap_once_setup_is_done,
    fill_random_bytes,
    NULL,
  };
  g_portal.is_setup_ready =
    sc_setup_init(g_portal.setup_or_null, wifi->saved_networks,
                  &g_portal.radio_seen_by_setup, &wifi->device) == 0;
  if(g_portal.is_setup_ready && sc_setup_has_network(g_portal.setup_or_null)) {
    char line[LOG_LINE_BYTES];
    snprintf(line, sizeof line,
             "Wi-Fi: %" PRIu32 " saved network(s), joining as a station",
             sc_setup_saved_config(g_portal.setup_or_null)->network_count);
    log_line(line);
    join_the_saved_networks_in_turn(read_the_clock_ms());
    return 0;
  }
  log_line("Wi-Fi: no saved network, starting the setup AP");
  open_the_ap(false);
  return 0;
}

void sc_portal_poll(uint32_t now_ms) {
  if(the_wifi() == NULL) return;
  if(g_portal.has_polled &&
     now_ms - g_portal.last_poll_ms < SC_PORTAL_POLL_PERIOD_MS)
    return;
  g_portal.has_polled = true;
  g_portal.last_poll_ms = now_ms;
  step(now_ms);
}

int32_t sc_portal_forget_the_networks(void) {
  const sc_portal_wifi* wifi = the_wifi();
  if(wifi == NULL) return -1;
  if(sc_config_wipe(wifi->saved_networks) != 0) return -1;
  close_the_ap();
  g_portal.next_saved_network_index = 0;
  g_portal.is_pausing = false;
  open_the_ap(false);
  return 0;
}

static bool is_for_the_portal(const sc_conn_request* request) {
  return g_portal.is_ap_open &&
         g_portal.is_setup_ready &&
         request->local_ipv4_network_order == the_ap_address_network_order();
}

static const char* host_or_empty(const sc_http_request* head) {
  return head->host != NULL ? head->host : "";
}

static uint32_t length_within_the_apps_cap(size_t length) {
  return (uint32_t)length;
}

static void release_the_copy(void* copy) { free(copy); }

static void reply_with_a_copy_another_request_cannot_overwrite(
  sc_api_reply* reply, const sc_setup_reply* answer) {
  if(answer->body == NULL || answer->body_length == 0) {
    sc_portal_reply_from_setup(reply, answer);
    return;
  }
  void* copy = malloc(answer->body_length);
  if(copy == NULL) {
    sc_api_reply_error(reply, OUT_OF_MEMORY_CODE, "out of memory");
    return;
  }
  memcpy(copy, answer->body, answer->body_length);
  sc_api_reply_owned(reply, answer->status, answer->content_type,
                     SC_SETUP_REPLY_CACHE_CONTROL, copy, answer->body_length,
                     release_the_copy);
  reply->head.encoding = answer->content_encoding;
  reply->head.location = answer->location;
  reply->head.is_keep_alive = false;
}

static void answer_from_setup(const sc_conn_request* request,
                              sc_api_reply* reply) {
  const sc_http_request* head = request->head;
  const char* body_or_null = request->body_length > 0 ? request->body : NULL;
  sc_setup_reply answer;
  sc_setup_handle(g_portal.setup_or_null, head->method, host_or_empty(head),
                  head->raw_target, body_or_null,
                  length_within_the_apps_cap(request->body_length), &answer);
  reply_with_a_copy_another_request_cannot_overwrite(reply, &answer);
}

static void redirect_to_https_without_the_port(const sc_conn_request* request,
                                               sc_api_reply* reply) {
  char location[SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES];
  const sc_http_request* head = request->head;
  ft_err error;
  if(sc_app_redirect_location(location, sizeof location, host_or_empty(head),
                              head->raw_target, IS_THE_PORT_KEPT,
                              &error) != 0) {
    sc_api_reply_error(reply, BAD_REDIRECT_CODE, error.message);
    return;
  }
  sc_api_reply_redirect(reply, location);
}

static sc_api_route_result route_port_80(void* context,
                                         const sc_conn_request* request,
                                         sc_api_reply* reply) {
  (void)context;
  if(is_for_the_portal(request)) {
    answer_from_setup(request, reply);
  } else {
    redirect_to_https_without_the_port(request, reply);
  }
  reply->head.cache = SC_SETUP_REPLY_CACHE_CONTROL;
  reply->head.is_keep_alive = false;
  return SC_API_REPLIED;
}

static sc_conn_body_destination take_body_memory_up_to_the_setup_limit(
  void* context, const sc_conn_request* request, sc_api_reply* refusal) {
  (void)context;
  uint64_t length = request->head->content_length;
  if(length > SC_SETUP_BODY_MAX)
    return sc_conn_refuse_the_body(refusal, SC_PORTAL_BODY_TOO_LONG_CODE,
                                   SC_PORTAL_BODY_TOO_LONG_MESSAGE);
  char* memory = length > 0 ? malloc((size_t)length + 1) : NULL;
  return sc_conn_body_in_memory_or_503(memory, length, refusal);
}

static void give_body_memory(void* context, char* body) {
  (void)context;
  free(body);
}

static const sc_conn_config g_conn = {
  .route = route_port_80,
  .choose_the_body_destination = take_body_memory_up_to_the_setup_limit,
  .give_body_memory = give_body_memory,
  .memory = {sc_app_take_heap_memory_or_null, sc_app_give_back_heap_memory,
             NULL},
  .idle_close_ms = SC_PORTAL_IDLE_CLOSE_MS,
  .exchange_max_ms_or_0 = SC_PORTAL_EXCHANGE_MAX_MS,
};

const sc_conn_config* sc_portal_conn_config(void) { return &g_conn; }

static bool is_portal_path(const char* path) {
  for(size_t i = 0; i < sizeof PORTAL_PATHS / sizeof PORTAL_PATHS[0]; i++) {
    if(strcmp(path, PORTAL_PATHS[i]) == 0) return true;
  }
  return false;
}

bool sc_portal_route(const sc_conn_request* request, sc_api_reply* reply) {
  const sc_http_request* head = request->head;
  if(is_portal_path(head->decoded_path) == false) return false;
  sc_setup_reply answer;
  if(the_wifi() == NULL) {
    sc_setup_handle_managed_by_the_system(head->method, head->decoded_path,
                                          &answer);
    sc_portal_reply_from_setup(reply, &answer);
    return true;
  }
  if(g_portal.is_ap_open == false || g_portal.is_setup_ready == false)
    return false;
  step(read_the_clock_ms());
  sc_setup_handle(g_portal.setup_or_null, head->method, SC_SETUP_AP_ADDRESS,
                  head->decoded_path, request->body,
                  length_within_the_apps_cap(request->body_length), &answer);
  reply_with_a_copy_another_request_cannot_overwrite(reply, &answer);
  return true;
}

static const void* body_or_nothing(const sc_setup_reply* setup_reply) {
  if(setup_reply->body == NULL) return "";
  return setup_reply->body;
}

static uint32_t body_length_or_zero(const sc_setup_reply* setup_reply) {
  if(setup_reply->body == NULL) return 0;
  return setup_reply->body_length;
}

void sc_portal_reply_from_setup(sc_api_reply* reply,
                                const sc_setup_reply* setup_reply) {
  sc_api_reply_borrowed(reply, setup_reply->status, setup_reply->content_type,
                        SC_SETUP_REPLY_CACHE_CONTROL,
                        body_or_nothing(setup_reply),
                        body_length_or_zero(setup_reply));
  reply->head.encoding = setup_reply->content_encoding;
  reply->head.location = setup_reply->location;
  reply->head.is_keep_alive = false;
}
