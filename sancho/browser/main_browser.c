/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash_in_memory.h"
#include "ft_microcode.h"
#include "ft_version.h"
#include "io_host.h"
#include "io_scsi.h"
#include "net_browser.h"
#include "platform_browser.h"
#include "sc_api.h"
#include "sc_app.h"
#include "sc_fake_portal.h"
#include "sc_fiber.h"
#include "sc_microcode_store.h"
#include "sc_server.h"
#include "sc_session.h"
#include "sc_tls.h"
#include "sc_ws.h"

#define BROWSER_EXPORT(name) __attribute__((export_name(name)))

#define SCANNER_THE_FAKE_PLAYS "micro-scan"
#define KEEP_A_SCANNER_THE_WORKER_CHOSE 0
#define CONNECTION_SLOTS NET_BROWSER_CONNECTIONS_MAX
#define CONNECTIONS_WAITING_MAX NET_BROWSER_CONNECTIONS_MAX
#define CONNECTION_IN_BYTES 2048
#define CONNECTION_OUT_BYTES 16384
#define FLASH_SECTOR_BYTES_AS_ON_THE_PICO 4096u
#define FLASH_PAGE_BYTES_AS_ON_THE_PICO 256u
#define MICROCODE_RECORD_COPIES 2u
#define MICROCODE_RECORD_END_BYTES \
  (SC_MICROCODE_STORE_OFFSET +     \
   MICROCODE_RECORD_COPIES * SC_MICROCODE_STORE_COPY_BYTES)
#define MICROCODE_FLASH_BYTES                                              \
  ((MICROCODE_RECORD_END_BYTES + FLASH_SECTOR_BYTES_AS_ON_THE_PICO - 1u) / \
   FLASH_SECTOR_BYTES_AS_ON_THE_PICO *                                     \
   FLASH_SECTOR_BYTES_AS_ON_THE_PICO)
#define NO_FALLBACK_HOST_IN_A_BROWSER ""
#define LOOK_AT_ONCE_MS 0
#define LATEST_DEADLINE_SHORT_OF_UNTIL_WOKEN (SC_FIBER_UNTIL_WOKEN - 1u)

typedef char a_connection_holds_a_whole_pull_of_the_app
  [CONNECTION_OUT_BYTES >= SC_APP_CONNECTION_OUT_BYTES_MIN ? 1 : -1];
typedef char the_fake_portals_lent_reply_leaves_whole_before_the_next_request
  [CONNECTION_OUT_BYTES >= SC_FAKE_PORTAL_CONNECTION_OUT_BYTES_MIN ? 1 : -1];

static flash_in_memory g_microcode_memory;
static sc_flash g_microcode_flash;
static flash_in_memory g_setup_memory;
static sc_flash g_setup_flash;
static sc_fake_portal_config g_fake_portal;
static sc_app_config g_app;
static sc_net g_net;
static sc_server_config g_server_config;
static sc_server g_server;
static bool g_has_tried_to_start;

static void say_scsi_start_message(void* context, const char* text) {
  (void)context;
  fprintf(stderr, "ftwebd: %s", text);
}

static void open_the_microcode_flash(void) {
  if(flash_in_memory_open(&g_microcode_memory, MICROCODE_FLASH_BYTES,
                          FLASH_SECTOR_BYTES_AS_ON_THE_PICO,
                          FLASH_PAGE_BYTES_AS_ON_THE_PICO,
                          &g_microcode_flash) == 0)
    return;
  fprintf(stderr, "ftwebd: no memory for the microcode store\n");
}

static int32_t start_the_fake_portal(void) {
  if(flash_in_memory_open(&g_setup_memory, SC_FAKE_PORTAL_FLASH_BYTES,
                          SC_FAKE_PORTAL_FLASH_SECTOR_BYTES,
                          SC_FAKE_PORTAL_FLASH_PAGE_BYTES, &g_setup_flash) != 0)
    return -1;
  g_fake_portal.platform = platform_browser();
  g_fake_portal.flash = &g_setup_flash;
  return sc_fake_portal_start(&g_fake_portal);
}

static sc_api_route_result route_the_fake_portals_paths(
  void* unused_context, const sc_conn_request* request, sc_api_reply* reply) {
  (void)unused_context;
  sc_fake_portal_route(request, reply);
  return SC_API_REPLIED;
}

static void name_nothing_a_browser_serves_no_tls(sc_tls_names* names) {
  (void)names;
}

static void drop_nothing_a_browser_serves_no_tls(void) {}

static int32_t start_the_platform(void) {
  setenv("FTIO_FAKE_DEVS", SCANNER_THE_FAKE_PLAYS,
         KEEP_A_SCANNER_THE_WORKER_CHOSE);
  if(start_the_fake_portal() != 0) {
    fprintf(stderr, "ftwebd: the setup portal did not start\n");
    return -1;
  }
  if(sc_ws_init_crypto() != 0) {
    fprintf(stderr, "ftwebd: crypto init failed (the data socket)\n");
    return -1;
  }
  io_host_init();
  if(io_scsi_init(say_scsi_start_message, NULL) != 0) return -1;
  open_the_microcode_flash();
  return 0;
}

static int32_t make_the_app_config(void) {
  uint32_t random_run_id_for_the_page = 0;
  if(platform_browser_read_random((uint8_t*)&random_run_id_for_the_page,
                                  sizeof random_run_id_for_the_page) != 0) {
    fprintf(stderr, "ftwebd: no random boot id\n");
    return -1;
  }
  memset(&g_app, 0, sizeof g_app);
  g_app.platform = platform_browser();
  g_app.microcode_data = &g_microcode_flash;
  g_app.microcode_data_mapped_or_null = NULL;
  g_app.known_microcode = ft_microcode_tested;
  g_app.known_microcode_count = ft_microcode_tested_count;
  g_app.run_id = random_run_id_for_the_page;
  g_app.version = FT_VERSION;
  g_app.controller_alive_ms = SC_SESSION_ALIVE_MS;
  g_app.data_socket_ping_ms = SC_API_SOCKET_PING_MS;
  g_app.redirect_fallback_host = NO_FALLBACK_HOST_IN_A_BROWSER;
  g_app.extra_route_or_null = route_the_fake_portals_paths;
  g_app.name_this_machine = name_nothing_a_browser_serves_no_tls;
  g_app.after_a_new_certificate = drop_nothing_a_browser_serves_no_tls;
  return 0;
}

static int32_t start_the_connection_table(void) {
  sc_server_slot* slots = calloc(CONNECTION_SLOTS, sc_server_slot_bytes());
  sc_net_handle* waiting = calloc(CONNECTIONS_WAITING_MAX, sizeof *waiting);
  char* in_buffers = calloc(CONNECTION_SLOTS, CONNECTION_IN_BYTES);
  char* out_buffers = calloc(CONNECTION_SLOTS, CONNECTION_OUT_BYTES);
  if(slots == NULL ||
     waiting == NULL ||
     in_buffers == NULL ||
     out_buffers == NULL) {
    free(slots);
    free(waiting);
    free(in_buffers);
    free(out_buffers);
    return -1;
  }
  g_net = net_browser_interface();
  memset(&g_server_config, 0, sizeof g_server_config);
  g_server_config.net = &g_net;
  g_server_config.connection = sc_app_conn_config();
  g_server_config.is_tls = false;
  g_server_config.slots = slots;
  g_server_config.slot_count = CONNECTION_SLOTS;
  g_server_config.waiting = waiting;
  g_server_config.waiting_capacity = CONNECTIONS_WAITING_MAX;
  g_server_config.platform = platform_browser();
  g_server_config.in_buffers = in_buffers;
  g_server_config.in_bytes_per_slot = CONNECTION_IN_BYTES;
  g_server_config.out_buffers = out_buffers;
  g_server_config.out_bytes_per_slot = CONNECTION_OUT_BYTES;
  g_server_config.silent_slot_yields_after_ms =
    SC_APP_SILENT_CONNECTION_YIELDS_AFTER_MS;
  sc_server_init(&g_server, &g_server_config);
  platform_browser_count_the_connections_of(&g_server);
  return 0;
}

static void note_whether_ready(void* context, sc_net_handle handle,
                               bool wants_read, bool wants_write) {
  bool* is_any_ready = context;
  if(net_browser_is_ready(handle, wants_read, wants_write))
    *is_any_ready = true;
}

static bool is_any_connection_ready(void) {
  bool is_any_ready = false;
  sc_server_for_each_interest(&g_server, note_whether_ready, &is_any_ready);
  return is_any_ready;
}

static uint32_t deadline_ms_after(uint32_t wait_ms) {
  uint32_t deadline_ms = sc_fiber_now_ms() + wait_ms;
  if(deadline_ms == SC_FIBER_UNTIL_WOKEN)
    deadline_ms = LATEST_DEADLINE_SHORT_OF_UNTIL_WOKEN;
  return deadline_ms;
}

static void serve_until_the_page_goes(void* unused_argument) {
  (void)unused_argument;
  for(;;) {
    platform_browser_forget_the_wakes();
    sc_server_poll_is_busy(&g_server, sc_fiber_now_ms());
    uint32_t wait_ms = sc_server_ms_until_next_look(&g_server);
    uint32_t ms_until_tick_due = sc_app_poll(sc_fiber_now_ms());
    if(ms_until_tick_due < wait_ms) wait_ms = ms_until_tick_due;
    if(platform_browser_was_woken() || is_any_connection_ready())
      wait_ms = LOOK_AT_ONCE_MS;
    sc_fiber_wait_until(deadline_ms_after(wait_ms));
  }
}

BROWSER_EXPORT("ftwebd_browser_start")
int32_t ftwebd_browser_start(void) {
  if(g_has_tried_to_start) return -1;
  g_has_tried_to_start = true;
  if(start_the_platform() != 0) return -1;
  if(make_the_app_config() != 0) return -1;
  if(sc_app_start(&g_app) != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
  if(start_the_connection_table() != 0) {
    fprintf(stderr, "ftwebd: no memory for the connection table\n");
    return -1;
  }
  if(sc_fiber_start(serve_until_the_page_goes, NULL) < 0) {
    fprintf(stderr, "ftwebd: cannot start the network loop\n");
    return -1;
  }
  net_browser_start_serving();
  return 0;
}
