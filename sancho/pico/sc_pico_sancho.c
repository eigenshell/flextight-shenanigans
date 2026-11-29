/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_sancho.h. ftwebd.c's main and its helpers (check_file, the
 * pump, the tick) for the Pico; the routes as ftwebd's (/setup/microcode
 * its own, the rest Sancho's API). */
#include "sc_pico_sancho.h"

#include <inttypes.h>
#include <pico/rand.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../ftio/io_scsi.h"
#include "ft_dmax_text.h"
#include "ft_focus.h"
#include "ft_focus_text.h"
#include "ft_focusmap.h"
#include "io_scsi_pico.h"
#include "lwip/apps/mdns.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "outputs.h"
#include "sc_api.h"
#include "sc_conn.h"
#include "sc_events.h"
#include "sc_flash.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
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
#include "sc_pico_wifi.h"
#include "sc_queue.h"
#include "sc_version.h"
#include "sc_ws.h"

/* the lamp every queue scan uses (ft's jobs) */
#define QUEUE_LAMP 255
/* a request body at its longest: the focus map's lines, focus.txt and
 * dmax.txt are a few KB (ftwebd's HTTP_BODY_MAX) */
#define BODY_MAX (16 * 1024)
/* the microcode image's route takes up to this (64 KiB) */
#define UPLOAD_PATH "/setup/microcode"
#define UPLOAD_BODY_MAX (64 * 1024)
/* a kept connection with no request this long closes */
#define IDLE_MS 30000
/* the watchdog's checks per alive_ms, at least; at most a second apart */
#define WATCHDOG_CHECKS_PER_ALIVE 10
#define WATCHDOG_MS 1000
/* the station's address looked at, and the status logged, this often */
#define STATION_LOOK_MS 1000
#define STATUS_LOG_MS 60000
/* the mDNS name: sancho.local */
#define MDNS_HOST "sancho"
/* the redirect's Location at its longest */
#define LOCATION_MAX 320

static ft_lens g_lens;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_queue g_queue;
static sc_events g_events;
static sc_api g_api;
static sc_conn_config g_conn;
static sc_flash g_data_flash;
static bool g_is_running;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static uint32_t queue_clock(void* context) {
  (void)context;
  return now_ms();
}

/* --- the scanner's own files */

/* focus.txt and dmax.txt checked by libft's parsers before a PUT is kept
 * (sc_api's check_file) */
static int32_t check_file(void* context, const char* name, const char* text,
                          size_t n, char* reason) {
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

/* focus.txt from the store (read once at start), else the built-in
 * curve */
static void load_lens(void) {
  uint32_t length = 0;
  const uint8_t* text = sc_pico_store_find("focus.txt", &length);
  ft_err error;
  g_lens = ft_lens_default;
  if(text == NULL) {
    sc_pico_log("sancho: focus.txt: none; the built-in curve");
    return;
  }
  if(ft_parse_lens(&g_lens, (const char*)text, length, &error) != 0) {
    sc_pico_log("sancho: focus.txt: %s; the built-in curve", error.message);
    g_lens = ft_lens_default;
    return;
  }
  sc_pico_log("sancho: focus.txt: this scanner's fit");
}

/* sc_focusmap_store: the whole text into the store (formatted on the
 * heap for the write: Sancho keeps no copy) */
static int32_t store_focusmap(void* context, const ft_focusmap* map) {
  (void)context;
  char* text = malloc(FT_FOCUSMAP_TEXT_MAX);
  if(text == NULL) {
    sc_pico_log("sancho: the focus map is not stored (out of memory)");
    return -1;
  }
  size_t length = ft_format_focusmap(map, text, FT_FOCUSMAP_TEXT_MAX);
  int32_t written =
    length < FT_FOCUSMAP_TEXT_MAX
      ? sc_pico_store_write("focusmap", (const uint8_t*)text, length)
      : -1;
  free(text);
  if(written != 0) sc_pico_log("sancho: the focus map is not stored (flash)");
  return written;
}

static void load_focusmap(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t length = 0;
  const uint8_t* text = sc_pico_store_find("focusmap", &length);
  sc_focusmap_init(&g_focusmap, store_focusmap, NULL);
  sc_focusmap_origin origin =
    sc_focusmap_load(&g_focusmap, (const char*)text, length, reason);
  if(text == NULL) {
    sc_pico_log("sancho: no focus map yet");
  } else if(origin == SC_FOCUSMAP_CORRUPT) {
    sc_pico_log("sancho: the focus map is corrupt (%s): an empty one", reason);
  } else {
    sc_pico_log("sancho: the focus map loaded");
  }
}

/* --- the executor's helpers */

/* the watchdog: no page alive, the ring's unsaved data goes */
static void drop_data(void* context) {
  (void)context;
  sc_data_drop(outputs_data());
}

/* sc_data: a push nobody read for SC_DATA_READER_TIMEOUT_MS; the task
 * stops as the page's Stop would */
static void stop_unread(void* context, uint32_t task) {
  (void)context;
  sc_pico_log("sancho: task %" PRIu32 ": no reader: it stops", task);
  sc_queue_delete(&g_queue, task);
}

/* the initiator's idle hook: nothing (core 1 waits for the target; core
 * 0 feeds the watchdog on its own) */
static void bus_idle(void* context) { (void)context; }

/* --- the routes */

static int check_length(const char* path, uint64_t length) {
  if(length > UPLOAD_BODY_MAX ||
     (length > BODY_MAX && strcmp(path, UPLOAD_PATH) != 0)) {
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

/* /setup/microcode: GET a viewer's, POST the controller's */
static void route_microcode(const sc_conn_request* request,
                            sc_api_reply* reply) {
  const sc_http_request* head = request->head;
  sc_api_check check = sc_api_touch(&g_api, head->token);
  if(strcmp(head->method, "GET") == 0) {
    sc_pico_scanner_get_microcode(reply);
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
  sc_pico_scanner_post_microcode(reply, request->body, request->body_length,
                                 sc_queue_has_job(&g_queue));
}

static sc_api_route_result route(void* context, const sc_conn_request* request,
                                 sc_api_reply* reply) {
  (void)context;
  const sc_http_request* head = request->head;
  if(strcmp(head->path, UPLOAD_PATH) == 0) {
    route_microcode(request, reply);
    return SC_API_REPLIED;
  }
  sc_api_request api_request = {
    head->method,       head->path,          head->query,
    head->token,        head->if_none_match, head->last_event_id,
    head->is_websocket, request->body,       request->body_length};
  return sc_api_route(&g_api, &api_request, reply);
}

/* --- port 80 on the station: a redirect to https */

static void answer_redirect(void* context, const sc_pico_http_request* request,
                            const uint8_t* body, sc_setup_reply* reply) {
  static char location[LOCATION_MAX];
  char host[LOCATION_MAX / 2];
  (void)context;
  (void)body;
  /* the Host without its port; none: the station's address */
  snprintf(host, sizeof host, "%s", request->host);
  char* colon = strchr(host, ':');
  if(colon != NULL) *colon = '\0';
  struct netif* station = sc_pico_wifi_station();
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

static const sc_pico_http_site redirect_site = {NULL, answer_redirect, NULL,
                                                NULL};

/* --- the loop's steps */

/* every change of the queue as a "queue" event; the focus map stored at
 * each job's end (ftwebd.c's pump) */
static void pump(void) {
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
  if(had_job && !has_job) sc_focusmap_flush(&g_focusmap);
  had_job = has_job;
}

/* the API's watchdog: every alive_ms / 10, at most a second apart */
static void tick(uint32_t now) {
  static uint32_t last_ms;
  static bool has_ticked;
  uint32_t period_ms = sc_api_alive_ms(&g_api) / WATCHDOG_CHECKS_PER_ALIVE;
  if(period_ms > WATCHDOG_MS) period_ms = WATCHDOG_MS;
  if(has_ticked && now - last_ms < period_ms) return;
  has_ticked = true;
  last_ms = now;
  sc_api_tick(&g_api);
}

/* the station's address: the certificate names it, mDNS answers on it */
static void look_at_station(uint32_t now) {
  static uint32_t looked_ms;
  static uint32_t address;
  static bool is_mdns_on;
  if(now - looked_ms < STATION_LOOK_MS) return;
  looked_ms = now;
  struct netif* station = sc_pico_wifi_station();
  if(station == NULL) return;
  uint32_t current = ip4_addr_get_u32(netif_ip4_addr(station));
  if(current == 0 || current == address) return;
  address = current;
  if(sc_pico_tls_cover(current)) sc_pico_server_drop_handshakes();
  if(is_mdns_on == false) {
    is_mdns_on = mdns_resp_add_netif(station, MDNS_HOST) == ERR_OK;
    if(is_mdns_on == false) sc_pico_log("sancho: no mDNS name");
  } else {
    mdns_resp_announce(station);
  }
  sc_pico_log("sancho: https://%s/ (https://" MDNS_HOST ".local/)",
              ip4addr_ntoa(netif_ip4_addr(station)));
}

static void log_status(uint32_t now) {
  static uint32_t logged_ms;
  if(now - logged_ms < STATUS_LOG_MS) return;
  logged_ms = now;
  sc_pico_log(
    "status: heap free %u, stack core0 %u/%u core1 %u/%u, "
    "https %u in use %u waiting",
    (unsigned)sc_pico_heap_free(), (unsigned)sc_pico_core0_stack_used(),
    (unsigned)SC_PICO_CORE0_STACK_BYTES, (unsigned)sc_pico_core1_stack_used(),
    (unsigned)SC_PICO_CORE1_STACK_BYTES, (unsigned)sc_pico_server_in_use(),
    (unsigned)sc_pico_server_waiting());
}

/* --- the public functions */

void sc_pico_sancho_setup(void) {
  if(sc_pico_store_open() != 0)
    sc_pico_log("sancho: flash below 4 MB: no store, nothing is kept");
  if(sc_pico_flash_open(&g_data_flash) != 0)
    sc_pico_log("sancho: flash below 4 MB: no microcode store");
  if(sc_pico_tls_init() != 0) {
    sc_pico_log("sancho: no HTTPS: the page is not served");
    return;
  }
  load_lens();

  /* the initiator on the board's pins (Part G: not on a real bus yet) */
  const sc_pico_scsi_bus_ops* bus = sc_pico_scsi_bus_open(bus_idle);
  sc_pico_scsi_init(bus);
  io_scsi_pico_start(bus);

  /* this run's id, random: the page tells a new run's events from an
   * earlier run's by it */
  uint32_t boot = get_rand_32();
  sc_events_init(&g_events, boot);
  sc_events_set_wake(&g_events, sc_pico_runtime_wake, NULL);
  outputs_config outputs;
  outputs.abort = &g_queue.abort;
  outputs.events = &g_events;
  outputs_init(&outputs);
  sc_data_set_wake(outputs_data(), sc_pico_runtime_wake, NULL);
  sc_ledger_init(&g_ledger, boot);
  load_focusmap();
  sc_pico_scanner_init(&g_data_flash, outputs_message);

  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &g_lens;
  config.lamp = QUEUE_LAMP;
  config.first_hold_ms = SC_PICO_SCANNER_FIRST_HOLD_MS;
  config.outputs = outputs_for_queue();
  config.scanner = sc_pico_scanner_for_queue();
  config.ledger = &g_ledger;
  config.now_ms = queue_clock;
  config.message = outputs_message;
  config.changed = sc_pico_runtime_wake;
  sc_queue_init(&g_queue, &config);
  sc_data_watch(outputs_data(), queue_clock, stop_unread, NULL);

  sc_api_config api;
  memset(&api, 0, sizeof api);
  api.queue = &g_queue;
  api.ledger = &g_ledger;
  api.focusmap = &g_focusmap;
  api.events = &g_events;
  api.platform = sc_pico_platform();
  api.alive_ms = SC_SESSION_ALIVE_MS;
  api.version = SC_VERSION;
  api.check_file = check_file;
  api.data = outputs_data();
  api.ping_ms = SC_API_SOCKET_PING_MS;
  api.gone = drop_data;
  sc_api_init(&g_api, &api);

  memset(&g_conn, 0, sizeof g_conn);
  g_conn.api = &g_api;
  g_conn.route = route;
  g_conn.check_length = check_length;
  g_conn.body_take = body_take;
  g_conn.body_give = body_give;
  g_conn.websocket_reply = sc_ws_handshake_reply;
  g_conn.idle_ms = IDLE_MS;

  /* core 1: the executor; its first job opens the scanner */
  if(sc_queue_start(&g_queue) != 0) {
    sc_pico_log("sancho: the executor did not start");
    return;
  }
  sc_pico_scanner_start(&g_queue);
  if(sc_pico_server_start(&g_conn) != 0) {
    sc_pico_log("sancho: no HTTPS listener (lwIP out of PCBs)");
    return;
  }
  if(sc_pico_http_serve_station(&redirect_site) != 0)
    sc_pico_log("sancho: no redirect on port 80");
  mdns_resp_init();
  g_is_running = true;
  sc_pico_log("sancho: %s up: the executor on core 1, https on port %u",
              SC_STAMP, (unsigned)SC_PICO_SERVER_PORT);
}

bool sc_pico_sancho_poll(void) {
  if(g_is_running == false) return false;
  uint32_t now = now_ms();
  bool is_busy = sc_pico_server_poll(now);
  tick(now);
  pump();
  look_at_station(now);
  log_status(now);
  return is_busy;
}
