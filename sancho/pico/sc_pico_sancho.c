/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_sancho.h"

#include <pico/rand.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_microcode.h"
#include "io_scsi_pico.h"
#include "lwip/apps/mdns.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "sc_api.h"
#include "sc_app.h"
#include "sc_body.h"
#include "sc_flash.h"
#include "sc_pico_flash.h"
#include "sc_pico_log.h"
#include "sc_pico_net.h"
#include "sc_pico_platform.h"
#include "sc_pico_scsi.h"
#include "sc_pico_server.h"
#include "sc_pico_store.h"
#include "sc_pico_tls.h"
#include "sc_pico_usb_net.h"
#include "sc_pico_wifi.h"
#include "sc_version.h"

#define STATION_LOOK_PERIOD_MS 1000
#define MDNS_HOST "scanner"
#define REDIRECT_LOCATION_MAX_BYTES 320
#define REDIRECT_REFUSAL_QUOTED_MAX_BYTES 256
#define REDIRECT_REFUSAL_AROUND_THE_QUOTED "{\"error\":}"
#define REDIRECT_REFUSAL_JSON_MAX_BYTES \
  (REDIRECT_REFUSAL_QUOTED_MAX_BYTES +  \
   sizeof REDIRECT_REFUSAL_AROUND_THE_QUOTED)
#define REFUSAL_QUOTED_WHEN_THE_REASON_CANNOT_BE "\"refused\""
_Static_assert(REDIRECT_REFUSAL_JSON_MAX_BYTES <= REDIRECT_LOCATION_MAX_BYTES,
               "a redirect reply holds a Location or a refusal, in one buffer");

static sc_flash g_data_flash;
static sc_app_config g_app;
static char g_station_address_or_empty[IP4ADDR_STRLEN_MAX];
static bool g_is_running;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static void ignore_bus_idle(void* context) { (void)context; }

static const uint8_t* bytes_of_text(const char* text) {
  return (const uint8_t*)text;
}

static uint32_t write_refusal_json(char out[REDIRECT_LOCATION_MAX_BYTES],
                                   const ft_err* error) {
  char quoted[REDIRECT_REFUSAL_QUOTED_MAX_BYTES];
  if(sc_body_write_string(error->message, quoted, sizeof quoted) < 0)
    snprintf(quoted, sizeof quoted, REFUSAL_QUOTED_WHEN_THE_REASON_CANNOT_BE);
  snprintf(out, REDIRECT_REFUSAL_JSON_MAX_BYTES, "{\"error\":%s}", quoted);
  return (uint32_t)strlen(out);
}

static void answer_redirect(void* context, const sc_pico_http_request* request,
                            const uint8_t* body, sc_setup_reply* reply) {
  static char location_or_refusal[REDIRECT_LOCATION_MAX_BYTES];
  (void)context;
  (void)body;
  memset(reply, 0, sizeof *reply);
  ft_err error;
  if(sc_app_redirect_location(location_or_refusal, sizeof location_or_refusal,
                              request->host_or_empty, request->path, false,
                              &error) != 0) {
    reply->status = 400;
    reply->content_type = "application/json";
    reply->body_length = write_refusal_json(location_or_refusal, &error);
    reply->body = bytes_of_text(location_or_refusal);
    return;
  }
  reply->status = 302;
  reply->content_type = "text/plain; charset=utf-8";
  reply->body = bytes_of_text("");
  reply->body_length = 0;
  reply->location = location_or_refusal;
}

static const sc_pico_http_site_inside_lwip_callbacks redirect_site = {
  NULL, answer_redirect, NULL, NULL};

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
  snprintf(g_station_address_or_empty, sizeof g_station_address_or_empty, "%s",
           ip4addr_ntoa(netif_ip4_addr(station)));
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
              g_station_address_or_empty);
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

static void open_the_store(void) {
  if(sc_pico_store_open() != 0)
    sc_pico_log("flash below 4 MB: no store, nothing is kept");
  if(sc_pico_flash_open_data_partition(&g_data_flash) != 0)
    sc_pico_log("flash below 4 MB: no microcode store");
}

static void open_the_scsi_bus(void) {
  const sc_pico_scsi_bus_ops* bus = sc_pico_scsi_bus_open(ignore_bus_idle);
  sc_pico_scsi_init(bus);
  io_scsi_pico_start(bus);
}

static void make_the_app_config(void) {
  memset(&g_app, 0, sizeof g_app);
  g_app.platform = sc_pico_platform();
  g_app.microcode_data = &g_data_flash;
  g_app.microcode_data_mapped_or_null =
    sc_pico_flash_mapped_address(&g_data_flash, 0);
  g_app.known_microcode = ft_microcode_tested;
  g_app.known_microcode_count = ft_microcode_tested_count;
  g_app.run_id = get_rand_32();
  g_app.version = SC_VERSION;
  g_app.controller_alive_ms = SC_SESSION_ALIVE_MS;
  g_app.data_socket_ping_ms = SC_API_SOCKET_PING_MS;
  g_app.redirect_fallback_host = g_station_address_or_empty;
}

void sc_pico_sancho_setup(void) {
  if(sc_pico_usb_net_start() != 0)
    sc_pico_log("usb: the network over the cable did not fully start");
  open_the_store();
  if(sc_pico_tls_init() != 0) {
    sc_pico_log("no HTTPS: the page is not served");
    return;
  }
  open_the_scsi_bus();
  make_the_app_config();
  if(sc_app_start(&g_app) != 0) return;
  if(sc_pico_server_start(sc_app_conn_config()) != 0) {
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
  sc_app_poll(now);
  look_at_station(now);
  look_at_usb_link();
  return is_busy;
}
