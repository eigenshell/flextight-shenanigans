/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_sancho.h"

#include <inttypes.h>
#include <pico/cyw43_arch.h>
#include <pico/rand.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dmax_text.h"
#include "ft_focus.h"
#include "ft_focus_text.h"
#include "ft_focusmap.h"
#include "ft_microcode.h"
#include "io_scsi.h"
#include "io_scsi_pico.h"
#include "lwip/apps/mdns.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "sc_api.h"
#include "sc_conn.h"
#include "sc_events.h"
#include "sc_flash.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_microcode.h"
#include "sc_outputs.h"
#include "sc_pico_flash.h"
#include "sc_pico_log.h"
#include "sc_pico_net.h"
#include "sc_pico_platform.h"
#include "sc_pico_runtime.h"
#include "sc_pico_scanner.h"
#include "sc_pico_scsi.h"
#include "sc_pico_server.h"
#include "sc_pico_store.h"
#include "sc_pico_tls.h"
#include "sc_pico_usb_net.h"
#include "sc_pico_wifi.h"
#include "sc_queue.h"
#include "sc_scanner.h"
#include "sc_version.h"
#include "sc_ws.h"

#define QUEUE_SCAN_LAMP 255
#define REQUEST_BODY_MAX_BYTES (16 * 1024)
#define MICROCODE_UPLOAD_PATH "/setup/microcode"
#define MICROCODE_UPLOAD_BODY_MAX_BYTES (64 * 1024)
#define KEPT_CONNECTION_IDLE_CLOSE_MS 30000
#define API_WATCHDOG_CHECKS_PER_ALIVE_MIN 10
#define API_WATCHDOG_PERIOD_MAX_MS 1000
#define STATION_LOOK_PERIOD_MS 1000
#define STATUS_LOG_PERIOD_MS 60000
#define MDNS_HOST "scanner"
#define REDIRECT_LOCATION_MAX_BYTES 320

static ft_lens g_lens;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_queue g_queue;
static sc_events g_events;
static sc_api g_api;
static sc_conn_config g_conn;
static sc_flash g_data_flash;
static sc_microcode_config g_microcode;
static bool g_is_running;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static uint32_t queue_clock(void* context) {
  (void)context;
  return now_ms();
}

static int32_t check_scanner_file_text(void* context, const char* name,
                                       const char* text, size_t n,
                                       char* reason) {
  ft_err error;
  int32_t result;
  (void)context;
  if(strcmp(name, "focus.txt") == 0) {
    ft_lens lens;
    result = ft_parse_lens(&lens, text, n, &error);
  } else {
    ft_dmax_table table;
    result = ft_parse_dmax_table(&table, text, n, &error);
  }
  if(result != 0) snprintf(reason, SC_API_REASON_MAX, "%s", error.message);
  return result != 0 ? -1 : 0;
}

static void load_lens_or_default(void) {
  uint32_t length = 0;
  const uint8_t* text = sc_pico_store_find("focus.txt", &length);
  ft_err error;
  g_lens = ft_lens_default;
  if(text == NULL) {
    sc_pico_log("focus.txt: none; the built-in curve");
    return;
  }
  if(ft_parse_lens(&g_lens, (const char*)text, length, &error) != 0) {
    sc_pico_log("focus.txt: %s; the built-in curve", error.message);
    g_lens = ft_lens_default;
    return;
  }
  sc_pico_log("focus.txt: this scanner's fit");
}

static int32_t store_focusmap(void* context, const char* text, size_t length) {
  (void)context;
  int32_t written =
    sc_pico_store_write_pausing_core1("focusmap", (const uint8_t*)text, length);
  if(written != 0) sc_pico_log("the focus map is not stored (flash)");
  return written;
}

static void flush_focusmap(void) {
  char* text = malloc(FT_FOCUSMAP_TEXT_BYTES);
  if(text == NULL) {
    sc_pico_log("the focus map is not stored (out of memory)");
  }
  sc_focusmap_flush(&g_focusmap, text, FT_FOCUSMAP_TEXT_BYTES);
  free(text);
}

static void load_focusmap(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t length = 0;
  const uint8_t* text = sc_pico_store_find("focusmap", &length);
  sc_focusmap_init(&g_focusmap, store_focusmap, NULL);
  sc_focusmap_origin origin =
    sc_focusmap_load(&g_focusmap, (const char*)text, length, reason);
  if(text == NULL) {
    sc_pico_log("no focus map yet");
  } else if(origin == SC_FOCUSMAP_CORRUPT_STARTED_EMPTY) {
    sc_pico_log("the focus map is corrupt (%s): an empty one", reason);
  } else {
    sc_pico_log("the focus map loaded");
  }
}

static void drop_unsaved_data_when_no_page_alive(void* context) {
  (void)context;
  sc_data_drop(sc_outputs_data_ring());
}

static void stop_task_with_no_reader(void* context, uint32_t task) {
  (void)context;
  sc_pico_log("task %" PRIu32 ": no reader: it stops", task);
  sc_queue_delete(&g_queue, task);
}

static void ignore_bus_idle(void* context) { (void)context; }

static int check_length(const char* path, uint64_t length) {
  if(length > MICROCODE_UPLOAD_BODY_MAX_BYTES ||
     (length > REQUEST_BODY_MAX_BYTES &&
      strcmp(path, MICROCODE_UPLOAD_PATH) != 0)) {
    return 413;
  }
  return 0;
}

static char* body_take(void* context, size_t length) {
  (void)context;
  return malloc(length + 1);
}

static void body_give(void* context, char* body) {
  (void)context;
  free(body);
}

static void route_microcode(const sc_conn_request* request,
                            sc_api_reply* reply) {
  const sc_http_request* head = request->head;
  sc_api_check check = sc_api_touch(&g_api, head->token);
  if(strcmp(head->method, "GET") == 0) {
    sc_microcode_get(reply);
    return;
  }
  if(strcmp(head->method, "POST") != 0) {
    sc_api_reply_error(reply, 405, "GET or POST only");
    return;
  }
  switch(check) {
    case SC_API_CONTROLLER:
      break;
    case SC_API_NO_TOKEN:
      sc_api_reply_error(reply, 401, "no token: claim the session first");
      return;
    case SC_API_WRONG_TOKEN:
      sc_api_reply_error(reply, 403, "not the controller");
      return;
  }
  sc_microcode_post(reply, request->body, request->body_length,
                    sc_queue_has_job(&g_queue));
}

static sc_api_route_result route(void* context, const sc_conn_request* request,
                                 sc_api_reply* reply) {
  (void)context;
  const sc_http_request* head = request->head;
  if(strcmp(head->decoded_path, MICROCODE_UPLOAD_PATH) == 0) {
    route_microcode(request, reply);
    return SC_API_REPLIED;
  }
  sc_api_request api_request = {
    head->method,       head->decoded_path,  head->raw_query,
    head->token,        head->if_none_match, head->last_event_id,
    head->is_websocket, request->body,       request->body_length};
  return sc_api_route(&g_api, &api_request, reply);
}

static void copy_host_without_port(char* host, size_t host_capacity,
                                   const char* host_header) {
  snprintf(host, host_capacity, "%s", host_header);
  char* colon = strchr(host, ':');
  if(colon != NULL) *colon = '\0';
}

static void answer_redirect(void* context, const sc_pico_http_request* request,
                            const uint8_t* body, sc_setup_reply* reply) {
  static char location[REDIRECT_LOCATION_MAX_BYTES];
  char host[REDIRECT_LOCATION_MAX_BYTES / 2];
  (void)context;
  (void)body;
  copy_host_without_port(host, sizeof host, request->host_or_empty);
  struct netif* station = sc_pico_wifi_addressed_station_or_null();
  if(host[0] == '\0' && station != NULL)
    snprintf(host, sizeof host, "%s", ip4addr_ntoa(netif_ip4_addr(station)));
  snprintf(location, sizeof location, "https://%s%s", host, request->path);
  memset(reply, 0, sizeof *reply);
  reply->status = 302;
  reply->content_type = "text/plain; charset=utf-8";
  reply->body = (const uint8_t*)"";
  reply->body_length = 0;
  reply->location = location;
}

static const sc_pico_http_site_inside_lwip_callbacks redirect_site = {
  NULL, answer_redirect, NULL, NULL};

static void publish_queue_changes(void) {
  static uint64_t seen;
  static uint32_t newest_id;
  static bool has_pumped, had_job;
  sc_task_status task;
  sc_queue_status status;
  sc_queue_status_after(&g_queue, UINT32_MAX, NULL, &status);
  if(has_pumped == false || status.revision != seen) {
    sc_events_queue(&g_events);
    seen = status.revision;
    has_pumped = true;
  }
  while(sc_queue_status_after(&g_queue, newest_id, &task, NULL)) {
    newest_id = task.id;
    had_job = true;
  }
  bool has_job = sc_queue_has_job(&g_queue);
  if(had_job && !has_job) flush_focusmap();
  had_job = has_job;
}

static void tick_api_watchdog(uint32_t now) {
  static uint32_t last_ms;
  static bool has_ticked;
  uint32_t period_ms =
    sc_api_alive_ms(&g_api) / API_WATCHDOG_CHECKS_PER_ALIVE_MIN;
  if(period_ms > API_WATCHDOG_PERIOD_MAX_MS) {
    period_ms = API_WATCHDOG_PERIOD_MAX_MS;
  }
  if(has_ticked && now - last_ms < period_ms) return;
  has_ticked = true;
  last_ms = now;
  sc_api_run_watchdog(&g_api);
}

static void look_at_station(uint32_t now) {
  static uint32_t looked_ms;
  static uint32_t address;
  static bool is_mdns_on;
  if(now - looked_ms < STATION_LOOK_PERIOD_MS) return;
  looked_ms = now;
  struct netif* station = sc_pico_wifi_addressed_station_or_null();
  if(station == NULL) return;
  uint32_t current = ip4_addr_get_u32(netif_ip4_addr(station));
  if(current == 0 || current == address) return;
  address = current;
  if(sc_pico_tls_recertify_for_station(current)) {
    sc_pico_server_drop_handshakes();
  }
  if(is_mdns_on == false) {
    is_mdns_on = mdns_resp_add_netif(station, MDNS_HOST) == ERR_OK;
    if(is_mdns_on == false) sc_pico_log("no mDNS name");
  } else {
    mdns_resp_announce(station);
  }
  sc_pico_log("https://%s/ (https://" MDNS_HOST ".local/)",
              ip4addr_ntoa(netif_ip4_addr(station)));
}

static void look_at_usb_link(void) {
  static bool was_up;
  static bool is_mdns_on;
  bool is_up = sc_pico_usb_net_is_up();
  if(is_up == was_up) return;
  was_up = is_up;
  if(is_up == false) return;
  struct netif* usb = sc_pico_usb_net_netif();
  if(is_mdns_on == false) {
    is_mdns_on = mdns_resp_add_netif(usb, MDNS_HOST) == ERR_OK;
    if(is_mdns_on == false) sc_pico_log("usb: no mDNS name over the cable");
  } else {
    mdns_resp_restart(usb);
  }
  sc_pico_log("usb: https://%s/ over the cable",
              ip4addr_ntoa(netif_ip4_addr(usb)));
}

static int32_t get_signal_dbm_or_0_without_a_station(void) {
  int32_t rssi_dbm = 0;
  if(sc_pico_wifi_addressed_station_or_null() == NULL) return 0;
  if(cyw43_wifi_get_rssi(&cyw43_state, &rssi_dbm) != 0) return 0;
  return rssi_dbm;
}

static void log_status(uint32_t now) {
  static uint32_t logged_ms;
  if(now - logged_ms < STATUS_LOG_PERIOD_MS) return;
  logged_ms = now;
  sc_pico_log(
    "status: heap free %u, stack core0 %u/%u core1 %u/%u, "
    "https %u in use %u waiting, signal %ld dBm, usb %s",
    (unsigned)sc_pico_heap_free_bytes(),
    (unsigned)sc_pico_core0_stack_peak_bytes(),
    (unsigned)SC_PICO_CORE0_STACK_BYTES,
    (unsigned)sc_pico_core1_stack_peak_bytes(),
    (unsigned)SC_PICO_CORE1_STACK_BYTES,
    (unsigned)sc_pico_server_connections_in_use(),
    (unsigned)sc_pico_server_connections_waiting(),
    (long)get_signal_dbm_or_0_without_a_station(),
    sc_pico_usb_net_is_up() ? "up" : "down");
}

void sc_pico_sancho_setup(void) {
  if(sc_pico_usb_net_start() != 0)
    sc_pico_log("usb: the network over the cable did not fully start");
  if(sc_pico_store_open() != 0)
    sc_pico_log("flash below 4 MB: no store, nothing is kept");
  if(sc_pico_flash_open_data_partition(&g_data_flash) != 0)
    sc_pico_log("flash below 4 MB: no microcode store");
  if(sc_pico_tls_init() != 0) {
    sc_pico_log("no HTTPS: the page is not served");
    return;
  }
  load_lens_or_default();

  const sc_pico_scsi_bus_ops* bus = sc_pico_scsi_bus_open(ignore_bus_idle);
  sc_pico_scsi_init(bus);
  io_scsi_pico_start(bus);

  uint32_t boot_run_id = get_rand_32();
  sc_events_init(&g_events, boot_run_id);
  sc_events_set_wake(&g_events, sc_pico_runtime_wake, NULL);
  sc_outputs_config outputs;
  outputs.running_scan_abort_flag = &g_queue.abort;
  outputs.progress_line_events = &g_events;
  outputs.is_scan_failed_once_the_page_keeps_the_scanner_waiting = true;
  outputs.platform = sc_pico_platform();
  memset(&outputs.test_knobs, 0, sizeof outputs.test_knobs);
  sc_outputs_init(&outputs);
  sc_data_set_wake(sc_outputs_data_ring(), sc_pico_runtime_wake, NULL);
  sc_ledger_init(&g_ledger, boot_run_id);
  load_focusmap();

  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &g_lens;
  config.lamp = QUEUE_SCAN_LAMP;
  config.first_hold_ms = SC_SCANNER_WARM_LAMP_FIRST_HOLD_MS;
  config.outputs = sc_outputs_for_queue();
  config.ledger = &g_ledger;
  config.monotonic_ms_or_null = queue_clock;
  config.message = sc_outputs_message_target();
  config.changed = sc_pico_runtime_wake;
  sc_data_watch(sc_outputs_data_ring(), queue_clock, stop_task_with_no_reader,
                NULL);

  sc_api_config api;
  memset(&api, 0, sizeof api);
  api.queue = &g_queue;
  api.ledger = &g_ledger;
  api.focusmap = &g_focusmap;
  api.events = &g_events;
  api.platform = sc_pico_platform();
  api.controller_alive_ms = SC_SESSION_ALIVE_MS;
  api.version = SC_VERSION;
  api.check_file = check_scanner_file_text;
  api.data_ring = sc_outputs_data_ring();
  api.data_socket_ping_ms = SC_API_SOCKET_PING_MS;
  api.on_no_page_alive_or_null = drop_unsaved_data_when_no_page_alive;
  sc_api_init(&g_api, &api);

  memset(&g_conn, 0, sizeof g_conn);
  g_conn.api = &g_api;
  g_conn.route = route;
  g_conn.body_refusal_status_or_0 = check_length;
  g_conn.take_body_memory_or_null = body_take;
  g_conn.give_body_memory = body_give;
  g_conn.websocket_reply = sc_ws_handshake_reply;
  g_conn.idle_close_ms = KEPT_CONNECTION_IDLE_CLOSE_MS;

  memset(&g_microcode, 0, sizeof g_microcode);
  g_microcode.data = &g_data_flash;
  g_microcode.data_mapped_or_null =
    sc_pico_flash_mapped_address(&g_data_flash, 0);
  g_microcode.known = ft_microcode_tested;
  g_microcode.known_count = ft_microcode_tested_count;
  g_microcode.queue = &g_queue;
  g_microcode.events = &g_events;
  g_microcode.platform = sc_pico_platform();
  if(sc_pico_scanner_start(&g_microcode, sc_outputs_message_target(), &g_queue,
                           &config) != 0) {
    sc_pico_log("the executor did not start");
    return;
  }
  if(sc_pico_server_start(&g_conn) != 0) {
    sc_pico_log("no HTTPS listener (lwIP out of PCBs)");
    return;
  }
  if(sc_pico_http_serve_station(&redirect_site) != 0)
    sc_pico_log("no redirect on port 80");
  mdns_resp_init();
  g_is_running = true;
  sc_pico_log("%s up: the executor on core 1, https on port %u", SC_STAMP,
              (unsigned)SC_PICO_SERVER_PORT);
}

bool sc_pico_sancho_poll_is_busy(void) {
  if(g_is_running == false) return false;
  uint32_t now = now_ms();
  bool is_busy = sc_pico_server_poll_is_busy(now);
  tick_api_watchdog(now);
  publish_queue_changes();
  look_at_station(now);
  look_at_usb_link();
  log_status(now);
  return is_busy;
}
