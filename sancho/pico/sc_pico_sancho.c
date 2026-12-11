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
#include "sc_flash.h"
#include "sc_machine_names.h"
#include "sc_pico_build_day.h"
#include "sc_pico_bus_diary.h"
#include "sc_pico_flash.h"
#include "sc_pico_log.h"
#include "sc_pico_net_tcp.h"
#include "sc_pico_platform.h"
#include "sc_pico_scsi.h"
#include "sc_pico_store.h"
#include "sc_pico_usb_net.h"
#include "sc_pico_wifi.h"
#include "sc_server.h"
#include "sc_tls.h"
#include "sc_version.h"

#define STATION_LOOK_PERIOD_MS 1000
#define WEDGE_TEXT_CAPACITY 2048
#define MDNS_HOST "scanner"
#define NO_STATION_ADDRESS 0u
#define HTTPS_PORT 443
#define HTTPS_SLOTS 4
#define HTTPS_WAITING 8
#define HTTPS_CONNECTIONS (HTTPS_SLOTS + HTTPS_WAITING)
#define HTTPS_IN_BYTES 1024
#define HTTPS_OUT_BYTES 4096
_Static_assert(HTTPS_OUT_BYTES >= SC_APP_CONNECTION_OUT_BYTES_MIN,
               "an https connection holds a whole pull of the app's reply");
#define BROWSER_CONNECTIONS_PER_HOST 6
_Static_assert(HTTPS_SLOTS + HTTPS_WAITING >= BROWSER_CONNECTIONS_PER_HOST,
               "a browser's whole pool is served or waits, never refused");
_Static_assert(SC_PICO_FULL_SEND_WINDOWS_AT_ONCE <= HTTPS_SLOTS,
               "no more full windows than connections");
_Static_assert(HTTPS_WAITING <= UINT8_MAX, "lwIP's listen backlog is a u8_t");
#define HTTP_PORT 80
#define HTTP_SLOTS 1
#define HTTP_WAITING 4
#define HTTP_CONNECTIONS (HTTP_SLOTS + HTTP_WAITING)
#define HTTP_IN_BYTES 1024
#define HTTP_OUT_BYTES 1024
_Static_assert(HTTP_OUT_BYTES >= SC_PORTAL_CONNECTION_OUT_BYTES_MIN,
               "a port 80 connection holds the head of any portal reply");
_Static_assert(HTTP_SLOTS == 1,
               "the setup portal's reply is borrowed until the next request: "
               "one exchange at a time on port 80");
_Static_assert(HTTP_WAITING <= UINT8_MAX, "lwIP's listen backlog is a u8_t");

static const uint8_t SETUP_AP_ADDRESS[4] = SC_SETUP_AP_ADDRESS_BYTES;

static sc_flash g_data_flash;
static sc_app_config g_app;
static char g_station_address_or_empty[IP4ADDR_STRLEN_MAX];
static bool g_is_running;
static bool g_is_port_80_serving;
static sc_pico_net_tcp_connection g_https_connections[HTTPS_CONNECTIONS];
static sc_pico_net_tcp g_https_tcp;
static sc_net g_https_net;
static sc_server_slot g_https_slots[HTTPS_SLOTS];
static char g_https_in[HTTPS_SLOTS][HTTPS_IN_BYTES];
static char g_https_out[HTTPS_SLOTS][HTTPS_OUT_BYTES];
static sc_net_handle g_https_waiting[HTTPS_WAITING];
static sc_server_config g_https_config;
static sc_server g_https;
static sc_pico_net_tcp_connection g_http_connections[HTTP_CONNECTIONS];
static sc_pico_net_tcp g_http_tcp;
static sc_net g_http_net;
static sc_server_slot g_http_slots[HTTP_SLOTS];
static char g_http_in[HTTP_SLOTS][HTTP_IN_BYTES];
static char g_http_out[HTTP_SLOTS][HTTP_OUT_BYTES];
static sc_net_handle g_http_waiting[HTTP_WAITING];
static sc_server_config g_http_config;
static sc_server g_http;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static void ignore_bus_idle(void* context) { (void)context; }

static void list_the_scanners_addresses(sc_machine_addresses* addresses,
                                        uint32_t station_address_or_zero) {
  uint32_t setup_ap_address;
  memcpy(&setup_ap_address, SETUP_AP_ADDRESS, sizeof setup_ap_address);
  memset(addresses, 0, sizeof *addresses);
  sc_machine_addresses_set_host_name(addresses,
                                     MDNS_HOST SC_MACHINE_NAMES_MDNS_SUFFIX);
  sc_machine_addresses_add_ipv4(addresses, setup_ap_address);
  if(station_address_or_zero != NO_STATION_ADDRESS)
    sc_machine_addresses_add_ipv4(addresses, station_address_or_zero);
  sc_machine_addresses_add_ipv4(addresses,
                                sc_pico_usb_net_address_network_order());
}

static int32_t start_tls(void) {
  sc_tls_config config;
  memset(&config, 0, sizeof config);
  config.platform = sc_pico_platform();
  config.certificate_day_since_1970 = SC_BUILD_DAY_SINCE_1970;
  config.is_remade_when_the_certificate_day_changes = true;
  sc_machine_addresses addresses;
  list_the_scanners_addresses(&addresses, NO_STATION_ADDRESS);
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  return sc_tls_init(&config, &names);
}

static uint32_t station_address_or_zero(void) {
  struct netif* station = sc_pico_wifi_addressed_station_or_null();
  if(station == NULL) return NO_STATION_ADDRESS;
  return ip4_addr_get_u32(netif_ip4_addr(station));
}

static void list_the_scanners_addresses_now(sc_machine_addresses* addresses) {
  list_the_scanners_addresses(addresses, station_address_or_zero());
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
  if(current == NO_STATION_ADDRESS || current == address) return;
  address = current;
  snprintf(g_station_address_or_empty, sizeof g_station_address_or_empty, "%s",
           ip4addr_ntoa(netif_ip4_addr(station)));
  if(is_mdns_on == false) {
    is_mdns_on = mdns_resp_add_netif(station, MDNS_HOST) == ERR_OK;
    if(is_mdns_on == false) sc_pico_log("no mDNS name");
  } else
    mdns_resp_announce(station);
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
  } else
    mdns_resp_restart(usb);
  sc_pico_log("usb: https://%s/ over the cable",
              ip4addr_ntoa(netif_ip4_addr(usb)));
}

static char g_wedge_text[WEDGE_TEXT_CAPACITY];

static void log_every_line(const char* heading, const char* text,
                           size_t length) {
  size_t start = 0;
  while(start < length) {
    size_t end = start;
    while(end < length && text[end] != '\n') end++;
    sc_pico_log("%s%.*s", heading, (int)(end - start), text + start);
    start = end + 1;
  }
}

static void say_the_kept_wedge_record(void) {
  uint32_t length = 0;
  const uint8_t* kept = sc_pico_store_find(SC_API_WEDGE_RECORD_NAME, &length);
  if(kept == NULL) return;
  sc_pico_log("wedge: the last kept record, from flash:");
  log_every_line("wedge: ", (const char*)kept, length);
}

static void keep_a_new_wedge_record(void) {
  if(io_scsi_pico_take_a_new_wedge_text(g_wedge_text, sizeof g_wedge_text) ==
     false)
    return;
  size_t length = strlen(g_wedge_text);
  sc_pico_log("wedge: the scanner holds the bus; record:");
  log_every_line("wedge: ", g_wedge_text, length);
  if(sc_pico_store_write_pausing_core1(
       SC_API_WEDGE_RECORD_NAME, (const uint8_t*)g_wedge_text, length) != 0)
    sc_pico_log("wedge: the record could not be kept in flash");
}

static void open_the_store(void) {
  if(sc_pico_store_open() != 0)
    sc_pico_log("flash below 4 MB: no store, nothing is kept");
  say_the_kept_wedge_record();
  if(sc_pico_flash_open_data_partition(&g_data_flash) != 0)
    sc_pico_log("flash below 4 MB: no microcode store");
}

static void open_the_scsi_bus(void) {
  const sc_pico_scsi_bus_ops* bus = sc_pico_scsi_bus_open(ignore_bus_idle);
  sc_pico_scsi_init(bus);
  io_scsi_pico_start(bus);
  sc_pico_scsi_drain at_boot = sc_pico_scsi_drain_an_orphaned_transfer();
  sc_pico_diary_write_drain_text(&at_boot, g_wedge_text, sizeof g_wedge_text);
  sc_pico_log("scsi: boot check: %s", g_wedge_text);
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
  g_app.list_the_addresses = list_the_scanners_addresses_now;
}

static int32_t start_the_https_server(void) {
  if(sc_tls_ssl_config_or_null() == NULL) return -1;
  g_https_net = sc_pico_net_tcp_interface(&g_https_tcp);
  memset(&g_https_config, 0, sizeof g_https_config);
  g_https_config.net = &g_https_net;
  g_https_config.connection = sc_app_conn_config();
  g_https_config.is_tls = true;
  g_https_config.slots = g_https_slots;
  g_https_config.slot_count = HTTPS_SLOTS;
  g_https_config.waiting = g_https_waiting;
  g_https_config.waiting_capacity = HTTPS_WAITING;
  g_https_config.platform = sc_pico_platform();
  g_https_config.in_buffers = &g_https_in[0][0];
  g_https_config.in_bytes_per_slot = HTTPS_IN_BYTES;
  g_https_config.out_buffers = &g_https_out[0][0];
  g_https_config.out_bytes_per_slot = HTTPS_OUT_BYTES;
  g_https_config.silent_slot_yields_after_ms =
    SC_APP_SILENT_CONNECTION_YIELDS_AFTER_MS;
  sc_server_init(&g_https, &g_https_config);
  sc_app_renew_the_handshakes_of(&g_https);
  return sc_pico_net_tcp_listen(&g_https_tcp, HTTPS_PORT, HTTPS_WAITING,
                                g_https_connections, HTTPS_CONNECTIONS);
}

static int32_t start_the_http_server(void) {
  g_http_net = sc_pico_net_tcp_interface(&g_http_tcp);
  memset(&g_http_config, 0, sizeof g_http_config);
  g_http_config.net = &g_http_net;
  g_http_config.connection = sc_portal_conn_config();
  g_http_config.is_tls = false;
  g_http_config.slots = g_http_slots;
  g_http_config.slot_count = HTTP_SLOTS;
  g_http_config.waiting = g_http_waiting;
  g_http_config.waiting_capacity = HTTP_WAITING;
  g_http_config.platform = sc_pico_platform();
  g_http_config.in_buffers = &g_http_in[0][0];
  g_http_config.in_bytes_per_slot = HTTP_IN_BYTES;
  g_http_config.out_buffers = &g_http_out[0][0];
  g_http_config.out_bytes_per_slot = HTTP_OUT_BYTES;
  g_http_config.silent_slot_yields_after_ms =
    SC_PORTAL_SILENT_CONNECTION_YIELDS_AFTER_MS;
  sc_server_init(&g_http, &g_http_config);
  return sc_pico_net_tcp_listen(&g_http_tcp, HTTP_PORT, HTTP_WAITING,
                                g_http_connections, HTTP_CONNECTIONS);
}

void sc_pico_sancho_setup(void) {
  if(sc_pico_usb_net_start() != 0)
    sc_pico_log("usb: the network over the cable did not fully start");
  g_is_port_80_serving = start_the_http_server() == 0;
  if(g_is_port_80_serving == false)
    sc_pico_log("no port 80: no redirect and no setup portal");
  open_the_store();
  if(start_tls() != 0) {
    sc_pico_log("no HTTPS: the page is not served");
    return;
  }
  open_the_scsi_bus();
  make_the_app_config();
  if(sc_app_start(&g_app) != 0) return;
  if(start_the_https_server() != 0) {
    sc_pico_log("no HTTPS listener (lwIP out of PCBs)");
    return;
  }
  mdns_resp_init();
  g_is_running = true;
  sc_pico_log("%s up: the executor on core 1, https on port %u", SC_STAMP,
              (unsigned)HTTPS_PORT);
}

static bool poll_port_80_is_busy(uint32_t now) {
  if(g_is_port_80_serving == false) return false;
  return sc_server_poll_is_busy(&g_http, now);
}

bool sc_pico_sancho_poll_is_busy(void) {
  uint32_t now = now_ms();
  bool is_port_80_busy = poll_port_80_is_busy(now);
  if(g_is_running == false) return is_port_80_busy;
  bool is_busy = sc_server_poll_is_busy(&g_https, now) || is_port_80_busy;
  sc_app_poll(now);
  keep_a_new_wedge_record();
  look_at_station(now);
  look_at_usb_link();
  return is_busy;
}

const sc_server* sc_pico_sancho_https_server(void) { return &g_https; }
