/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash_ram.h"
#include "sc_api_reply.h"
#include "sc_conn.h"
#include "sc_platform.h"
#include "sc_portal.h"
#include "sc_portal_page.h"
#include "sc_setup.h"
#include "test/ftest.h"

#define AP "192.168.4.1"
#define PORTAL_PAGE_LOCATION "Location: http://192.168.4.1/setup\r\n"
#define FINGERPRINT \
  "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
#define IPV4_BYTES 4
#define START_MS 1000
#define TURNS_MAX 64
#define REQUEST_BYTES (SC_SETUP_BODY_MAX + 4096)
#define REPLY_BYTES 16384
#define REQUEST_HEAD_BYTES 1024
#define A_BODY_FAR_OVER_THE_LIMIT_BYTES (1024 * 1024)
#define JOIN_HOME_OPEN "{\"ssid\":\"Home\",\"psk\":\"\"}"
#define JOIN_PAD ' '
#define PORT_80_IN_BYTES 1024
#define PORT_80_OUT_BYTES 1024
#define TRICKLE_BYTE_EVERY_MS 500

typedef char port_80_out_holds_any_portal_head
  [PORT_80_OUT_BYTES >= SC_PORTAL_CONNECTION_OUT_BYTES_MIN ? 1 : -1];
typedef char a_huge_body_is_far_over_the_limit
  [A_BODY_FAR_OVER_THE_LIMIT_BYTES > SC_SETUP_BODY_MAX ? 1 : -1];

typedef struct radio_script {
  uint32_t scan_starts;
  uint32_t join_starts;
  char joined_ssid[64];
  uint32_t networks_seen;
  const char* network_name_or_null;
} radio_script;

typedef struct client {
  char request[REQUEST_BYTES];
  size_t request_length;
  size_t bytes_sent_so_far;
  size_t read_at;
  bool has_closed_after_sending;
  char reply[REPLY_BYTES];
  size_t reply_length;
  uint32_t local_ipv4_network_order;
  bool is_slow_to_read;
} client;

static radio_script g_script;
static flash_ram g_ram;
static sc_flash g_flash;
static sc_portal_wifi g_wifi;
static client g_client;
static sc_conn g_conn;
static char g_in[PORT_80_IN_BYTES];
static char g_out[PORT_80_OUT_BYTES];

static int32_t scan_start(void* ctx) {
  radio_script* script = ctx;
  script->scan_starts++;
  return 0;
}

static int32_t scan_results(void* ctx, sc_setup_network* out, uint32_t capacity,
                            bool* is_busy) {
  const radio_script* script = ctx;
  *is_busy = false;
  uint32_t count =
    script->networks_seen < capacity ? script->networks_seen : capacity;
  for(uint32_t i = 0; i < count; i++) {
    memset(&out[i], 0, sizeof out[i]);
    memset(out[i].ssid, 'n', SC_CONFIG_SSID_MAX);
    snprintf(out[i].ssid, sizeof out[i].ssid, "%s-%02u",
             script->network_name_or_null != NULL ? script->network_name_or_null
                                                  : "network",
             (unsigned)i);
    out[i].ssid[strlen(out[i].ssid)] = 'n';
    out[i].rssi_dbm = (int16_t)(-40 - (int16_t)i);
  }
  return (int32_t)count;
}

static int32_t join_start(void* ctx, const char* ssid, const char* psk) {
  radio_script* script = ctx;
  (void)psk;
  script->join_starts++;
  snprintf(script->joined_ssid, sizeof script->joined_ssid, "%s", ssid);
  return 0;
}

static sc_setup_join join_poll(void* ctx, sc_setup_reason* reason,
                               uint8_t ipv4[4]) {
  (void)ctx;
  (void)ipv4;
  *reason = SC_SETUP_REASON_NONE;
  return SC_SETUP_JOIN_BUSY;
}

static void ap_close(void* ctx) { (void)ctx; }

static void ap_open(void* ctx) { (void)ctx; }

static int32_t fill_counting_bytes(void* ctx, uint8_t* out, uint32_t length) {
  (void)ctx;
  for(uint32_t i = 0; i < length; i++) out[i] = (uint8_t)i;
  return 0;
}

static const sc_setup_radio g_radio = {
  scan_start, scan_results,        join_start, join_poll,
  ap_close,   fill_counting_bytes, &g_script};

static uint32_t network_order(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  uint8_t bytes[IPV4_BYTES] = {a, b, c, d};
  uint32_t address;
  memcpy(&address, bytes, sizeof address);
  return address;
}

static uint32_t the_ap(void) { return network_order(192, 168, 4, 1); }

static uint32_t the_station(void) { return network_order(192, 0, 2, 7); }

static uint32_t read_the_start_clock(void* context) {
  (void)context;
  return START_MS;
}

static void drop_the_line(void* context, const char* line) {
  (void)context;
  (void)line;
}

static const sc_platform g_platform = {
  .now_ms = read_the_start_clock,
  .log = drop_the_line,
};

static void fresh_portal_on_the_ap(void) {
  memset(&g_script, 0, sizeof g_script);
  flash_ram_init(&g_ram, &g_flash);
  memset(&g_wifi, 0, sizeof g_wifi);
  g_wifi.radio = g_radio;
  g_wifi.ap_open = ap_open;
  g_wifi.saved_networks = &g_flash;
  memcpy(g_wifi.device.unique_id_last_4_hex_upper, "1A2B", 5);
  memcpy(g_wifi.device.ap_ssid, "Scanner-1A2B", sizeof "Scanner-1A2B");
  g_wifi.device.kind = SC_SETUP_SELF_FLASHED;
  memcpy(g_wifi.device.certificate_sha256_hex_or_empty, FINGERPRINT, 65);
  g_wifi.platform = &g_platform;
  CHECK(sc_portal_start(&g_wifi) == 0);
}

static int32_t read_what_the_client_sent(void* context, char* bytes, size_t n) {
  client* from = context;
  size_t left = from->bytes_sent_so_far - from->read_at;
  if(left == 0)
    return from->has_closed_after_sending ? SC_CONN_PEER_CLOSED : SC_CONN_AGAIN;
  size_t taken = n < left ? n : left;
  memcpy(bytes, from->request + from->read_at, taken);
  from->read_at += taken;
  return (int32_t)taken;
}

static int32_t write_to_the_client(void* context, const char* bytes, size_t n) {
  client* to = context;
  if(to->is_slow_to_read) return SC_CONN_AGAIN;
  CHECK(to->reply_length + n < sizeof to->reply);
  memcpy(to->reply + to->reply_length, bytes, n);
  to->reply_length += n;
  to->reply[to->reply_length] = '\0';
  return (int32_t)n;
}

static uint32_t the_local_address(void* context) {
  const client* on = context;
  return on->local_ipv4_network_order;
}

static void begin_a_connection(uint32_t local, const char* request,
                               size_t request_length) {
  memset(&g_client, 0, sizeof g_client);
  CHECK(request_length <= sizeof g_client.request);
  memcpy(g_client.request, request, request_length);
  g_client.request_length = request_length;
  g_client.local_ipv4_network_order = local;
  sc_conn_io io = {read_what_the_client_sent, write_to_the_client, NULL,
                   the_local_address, &g_client};
  sc_conn_buffers buffers = {g_in, sizeof g_in, g_out, sizeof g_out};
  sc_conn_begin(&g_conn, sc_portal_conn_config(), &io, &buffers, false,
                START_MS);
}

static const char* send_and_read_until_closed(uint32_t local,
                                              const char* request,
                                              size_t request_length) {
  begin_a_connection(local, request, request_length);
  g_client.bytes_sent_so_far = request_length;
  g_client.has_closed_after_sending = true;
  for(uint32_t turn = 0; turn < TURNS_MAX && g_conn.state != SC_CONN_CLOSED;
      turn++) {
    sc_conn_input(&g_conn, START_MS);
    sc_conn_output(&g_conn, START_MS);
  }
  CHECK(g_conn.state == SC_CONN_CLOSED);
  return g_client.reply;
}

static const char* get(uint32_t local, const char* host_or_null,
                       const char* target) {
  char request[REQUEST_HEAD_BYTES];
  int length =
    host_or_null == NULL
      ? snprintf(request, sizeof request, "GET %s HTTP/1.0\r\n\r\n", target)
      : snprintf(request, sizeof request, "GET %s HTTP/1.1\r\nHost: %s\r\n\r\n",
                 target, host_or_null);
  CHECK(length > 0 && (size_t)length < sizeof request);
  return send_and_read_until_closed(local, request, (size_t)length);
}

static const char* post_join_on_the_ap(const char* body, size_t body_length) {
  static char request[REQUEST_BYTES];
  int head = snprintf(request, sizeof request,
                      "POST /setup/join HTTP/1.1\r\nHost: " AP
                      "\r\nContent-Length: %zu\r\n\r\n",
                      body_length);
  CHECK(head > 0 && (size_t)head + body_length <= sizeof request);
  memcpy(request + head, body, body_length);
  return send_and_read_until_closed(the_ap(), request,
                                    (size_t)head + body_length);
}

static int status_of(const char* reply) {
  CHECK(strncmp(reply, "HTTP/1.1 ", strlen("HTTP/1.1 ")) == 0);
  return atoi(reply + strlen("HTTP/1.1 "));
}

static bool has(const char* text, const char* part) {
  return strstr(text, part) != NULL;
}

static const char* body_of(const char* reply) {
  const char* end_of_head = strstr(reply, "\r\n\r\n");
  CHECK(end_of_head != NULL);
  return end_of_head + strlen("\r\n\r\n");
}

static void check_closed_and_not_stored(const char* reply) {
  CHECK(has(reply, "Connection: close\r\n"));
  CHECK(has(reply, "Cache-Control: no-store\r\n"));
}

static void check_sent_to_the_portal_page(const char* reply) {
  CHECK(status_of(reply) == 302);
  CHECK(has(reply, PORTAL_PAGE_LOCATION));
  CHECK(has(reply, "Content-Length: 0\r\n"));
  check_closed_and_not_stored(reply);
}

static void check_redirected_to(const char* reply, const char* location) {
  char line[REQUEST_HEAD_BYTES];
  snprintf(line, sizeof line, "Location: %s\r\n", location);
  CHECK(status_of(reply) == 302);
  CHECK(has(reply, line));
  CHECK(has(reply, "Content-Length: 0\r\n"));
  check_closed_and_not_stored(reply);
}

static void test_ap_address_request_reaches_the_portal_page(void) {
  fresh_portal_on_the_ap();
  const char* reply = get(the_ap(), AP, "/setup");
  CHECK(status_of(reply) == 200);
  CHECK(has(reply, "Content-Type: text/html; charset=utf-8\r\n"));
  CHECK(has(reply, "Content-Encoding: gzip\r\n"));
  char length_line[REQUEST_HEAD_BYTES];
  snprintf(length_line, sizeof length_line, "Content-Length: %u\r\n",
           (unsigned)sc_portal_page_gzip_bytes);
  CHECK(has(reply, length_line));
  check_closed_and_not_stored(reply);
  const char* body = body_of(reply);
  CHECK((size_t)(g_client.reply + g_client.reply_length - body) ==
        sc_portal_page_gzip_bytes);
  CHECK(memcmp(body, sc_portal_page_gzip, sc_portal_page_gzip_bytes) == 0);
  reply = get(the_ap(), AP ":80", "/setup/status");
  CHECK(status_of(reply) == 200);
  CHECK(has(reply, "Content-Type: application/json\r\n"));
  CHECK(has(body_of(reply), "\"device\":\"Scanner-1A2B\""));
  check_closed_and_not_stored(reply);
}

static void test_any_host_on_the_ap_lands_on_setup(void) {
  static const char* probe_hosts[] = {"captive.apple.com",
                                      "connectivitycheck.gstatic.com",
                                      "www.msftconnecttest.com",
                                      "scanner.local",
                                      "192.168.4.2",
                                      AP ":8080",
                                      "",
                                      NULL};
  static const char* probe_paths[] = {"/hotspot-detect.html", "/generate_204",
                                      "/connecttest.txt", "/",
                                      "/library/test/success.html?x=1"};
  fresh_portal_on_the_ap();
  for(size_t host = 0; host < sizeof probe_hosts / sizeof probe_hosts[0];
      host++) {
    for(size_t path = 0; path < sizeof probe_paths / sizeof probe_paths[0];
        path++) {
      check_sent_to_the_portal_page(
        get(the_ap(), probe_hosts[host], probe_paths[path]));
    }
  }
  check_sent_to_the_portal_page(get(the_ap(), AP, "/"));
  CHECK(g_script.scan_starts == 0 && g_script.join_starts == 0);
}

static void test_station_address_request_gets_a_302_to_https(void) {
  fresh_portal_on_the_ap();
  check_redirected_to(get(the_station(), "192.0.2.7", "/x?y"),
                      "https://192.0.2.7/x?y");
  check_redirected_to(get(the_station(), "scanner.local:80", "/x?y"),
                      "https://scanner.local/x?y");
  check_redirected_to(get(the_station(), "captive.apple.com", "/setup"),
                      "https://captive.apple.com/setup");
  check_redirected_to(get(the_station(), AP, "/setup/status"),
                      "https://" AP "/setup/status");
  const char* no_host = get(the_station(), NULL, "/x");
  CHECK(status_of(no_host) == 400);
  CHECK(strcmp(body_of(no_host), "{\"error\":\"no Host: use https://\"}") == 0);
  check_closed_and_not_stored(no_host);
  const char* refused = get(the_station(), "192.0.2.7", "x");
  CHECK(status_of(refused) == 400);
  CHECK(strcmp(body_of(refused), "{\"error\":\"the address is not a path\"}") ==
        0);
  check_closed_and_not_stored(refused);
}

static void ask_for_a_location_of(size_t location_length) {
  static const char host[] = "192.0.2.7";
  static const char scheme[] = "https://";
  char target[SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES + 1];
  size_t target_length = location_length - strlen(scheme) - strlen(host);
  CHECK(target_length < sizeof target);
  memset(target, 'p', target_length);
  target[0] = '/';
  target[target_length] = '\0';
  const char* reply = get(the_station(), host, target);
  if(location_length < SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES) {
    char location[sizeof scheme + sizeof host + sizeof target];
    snprintf(location, sizeof location, "%s%s%s", scheme, host, target);
    CHECK(strlen(location) == location_length);
    check_redirected_to(reply, location);
    return;
  }
  CHECK(status_of(reply) == 400);
  CHECK(strcmp(body_of(reply),
               "{\"error\":\"the address is too long to redirect\"}") == 0);
  check_closed_and_not_stored(reply);
}

static void test_the_longest_redirect_fits_the_port_80_buffers(void) {
  fresh_portal_on_the_ap();
  ask_for_a_location_of(SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES - 1);
  ask_for_a_location_of(SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES);
}

static void test_portal_off_ap_address_gets_a_302(void) {
  sc_portal_stop();
  check_redirected_to(get(the_ap(), AP, "/setup"), "https://" AP "/setup");
  check_redirected_to(
    get(the_ap(), "captive.apple.com", "/hotspot-detect.html"),
    "https://captive.apple.com/hotspot-detect.html");
  fresh_portal_on_the_ap();
  check_redirected_to(get(0, AP, "/setup"), "https://" AP "/setup");
  CHECK(status_of(get(the_ap(), AP, "/setup")) == 200);
}

static void make_a_join_body(char* body, size_t length) {
  memset(body, JOIN_PAD, length);
  memcpy(body, JOIN_HOME_OPEN, strlen(JOIN_HOME_OPEN));
}

static void test_a_join_body_over_1024_bytes_is_refused(void) {
  static char body[SC_SETUP_BODY_MAX + 1];
  fresh_portal_on_the_ap();
  make_a_join_body(body, sizeof body);
  const char* refused = post_join_on_the_ap(body, SC_SETUP_BODY_MAX + 1);
  CHECK(status_of(refused) == 413);
  CHECK(strcmp(body_of(refused), "{\"error\":\"body: at most 1024 bytes\"}") ==
        0);
  check_closed_and_not_stored(refused);
  CHECK(g_script.join_starts == 0);
  char only_the_head_of_a_huge_body[REQUEST_HEAD_BYTES];
  int head = snprintf(
    only_the_head_of_a_huge_body, sizeof only_the_head_of_a_huge_body,
    "POST /setup/join HTTP/1.1\r\nHost: " AP "\r\nContent-Length: %d\r\n\r\n",
    A_BODY_FAR_OVER_THE_LIMIT_BYTES);
  CHECK(head > 0 && (size_t)head < sizeof only_the_head_of_a_huge_body);
  refused = send_and_read_until_closed(the_ap(), only_the_head_of_a_huge_body,
                                       (size_t)head);
  CHECK(status_of(refused) == 413);
  check_closed_and_not_stored(refused);
  CHECK(g_script.join_starts == 0);
  const char* joined = post_join_on_the_ap(body, SC_SETUP_BODY_MAX);
  CHECK(status_of(joined) == 202);
  CHECK(strcmp(body_of(joined), "{\"state\":\"joining\"}") == 0);
  check_closed_and_not_stored(joined);
  CHECK(g_script.join_starts == 1);
  CHECK(strcmp(g_script.joined_ssid, "Home") == 0);
}

static void check_refused_as_chunked(const char* request) {
  const char* refused =
    send_and_read_until_closed(the_ap(), request, strlen(request));
  CHECK(status_of(refused) == 400);
  CHECK(strcmp(body_of(refused),
               "{\"error\":\"chunked bodies are not supported\"}") == 0);
  CHECK(has(refused, "Connection: close\r\n"));
  CHECK(g_script.join_starts == 0);
}

static void test_a_chunked_body_is_refused(void) {
  fresh_portal_on_the_ap();
  check_refused_as_chunked("POST /setup/join HTTP/1.1\r\nHost: " AP
                           "\r\nTransfer-Encoding: chunked\r\n\r\n");
  check_refused_as_chunked("POST /setup/join HTTP/1.1\r\nHost: " AP
                           "\r\nTransfer-Encoding: chunked\r\n\r\n"
                           "18\r\n" JOIN_HOME_OPEN "\r\n0\r\n\r\n");
  check_refused_as_chunked("POST /setup/join HTTP/1.1\r\nHost: " AP
                           "\r\nContent-Length: 24\r\n"
                           "Transfer-Encoding: chunked\r\n\r\n" JOIN_HOME_OPEN);
}

static void step_the_connection_at(uint32_t now_ms) {
  sc_conn_input(&g_conn, now_ms);
  sc_conn_output(&g_conn, now_ms);
  sc_conn_close_if_stalled(&g_conn, now_ms);
}

static void test_a_trickling_client_is_closed_10_s_after_its_exchange_began(
  void) {
  static char request[REQUEST_HEAD_BYTES];
  fresh_portal_on_the_ap();
  int head = snprintf(request, sizeof request,
                      "GET /setup/status HTTP/1.1\r\nHost: " AP "\r\nX-Pad: ");
  CHECK(head > 0);
  memset(request + head, 'p', sizeof request - (size_t)head);
  begin_a_connection(the_ap(), request, sizeof request);
  uint32_t exchange_end_ms = START_MS + SC_PORTAL_EXCHANGE_MAX_MS;
  for(uint32_t now = START_MS; now < exchange_end_ms;
      now += TRICKLE_BYTE_EVERY_MS) {
    g_client.bytes_sent_so_far++;
    step_the_connection_at(now);
    CHECK(g_conn.state != SC_CONN_CLOSED);
  }
  g_client.bytes_sent_so_far++;
  step_the_connection_at(exchange_end_ms - 1);
  CHECK(g_conn.state != SC_CONN_CLOSED);
  g_client.bytes_sent_so_far++;
  step_the_connection_at(exchange_end_ms);
  CHECK(g_conn.state == SC_CONN_CLOSED);
  CHECK(g_client.reply_length == 0);
  CHECK(g_client.read_at == g_client.bytes_sent_so_far);
  CHECK(g_client.bytes_sent_so_far < g_client.request_length);
}

static void test_query_strings_reach_sc_setup(void) {
  fresh_portal_on_the_ap();
  const char* reply = get(the_ap(), AP, "/setup?from=probe");
  CHECK(status_of(reply) == 200);
  CHECK(has(reply, "Content-Encoding: gzip\r\n"));
  reply = get(the_ap(), AP, "/setup/status?t=1");
  CHECK(status_of(reply) == 200);
  CHECK(has(body_of(reply), "\"state\":\"idle\""));
  check_sent_to_the_portal_page(get(the_ap(), AP, "/?a=b"));
  reply = get(the_ap(), AP, "/setup%2Fstatus");
  CHECK(status_of(reply) == 404);
  check_closed_and_not_stored(reply);
}

static void answer_a_new_scan_over_https_while_port_80_waits(void) {
  static sc_http_request head;
  static sc_api_reply over_https;
  g_script.network_name_or_null = "other";
  memset(&head, 0, sizeof head);
  head.method = "GET";
  head.raw_target = "/setup/scan";
  snprintf(head.decoded_path, sizeof head.decoded_path, "/setup/scan");
  sc_conn_request request = {&head, NULL, 0, false, the_station()};
  memset(&over_https, 0, sizeof over_https);
  CHECK(sc_portal_route(&request, &over_https));
  sc_api_reply_end(&over_https);
}

static void test_a_slow_port_80_reply_keeps_its_own_setup_answer(void) {
  static const char scan[] = "GET /setup/scan HTTP/1.1\r\nHost: " AP "\r\n\r\n";
  fresh_portal_on_the_ap();
  g_script.networks_seen = SC_SETUP_SCAN_MAX;
  begin_a_connection(the_ap(), scan, sizeof scan - 1);
  g_client.bytes_sent_so_far = sizeof scan - 1;
  g_client.is_slow_to_read = true;
  for(uint32_t turn = 0; turn < TURNS_MAX; turn++) {
    sc_conn_input(&g_conn, START_MS);
    sc_conn_output(&g_conn, START_MS);
  }
  CHECK(g_client.reply_length == 0);
  answer_a_new_scan_over_https_while_port_80_waits();
  g_client.is_slow_to_read = false;
  for(uint32_t turn = 0; turn < TURNS_MAX && g_conn.state != SC_CONN_CLOSED;
      turn++) {
    sc_conn_input(&g_conn, START_MS);
    sc_conn_output(&g_conn, START_MS);
  }
  CHECK(g_conn.state == SC_CONN_CLOSED);
  CHECK(status_of(g_client.reply) == 200);
  const char* body = body_of(g_client.reply);
  static const char list_start[] = "{\"busy\":false,\"networks\":[";
  CHECK(strncmp(body, list_start, strlen(list_start)) == 0);
  CHECK(has(body, "other-") == false);
  CHECK(strcmp(body + strlen(body) - 2, "]}") == 0);
}

static void pull_whole_reply(sc_api_reply* reply, char* text, size_t capacity) {
  static char piece[SC_API_PULL_MIN];
  size_t length = 0;
  int32_t n;
  while((n = sc_api_reply_pull(reply, piece, sizeof piece)) > 0) {
    CHECK(length + (size_t)n < capacity);
    memcpy(text + length, piece, (size_t)n);
    length += (size_t)n;
  }
  CHECK(n == SC_API_PULL_DONE);
  text[length] = '\0';
}

static void test_the_setup_reply_is_mapped_and_borrowed_not_copied(void) {
  static uint8_t lent[] = "{\"lent\":1}";
  static sc_api_reply reply;
  static char text[REPLY_BYTES];
  sc_setup_reply answer = {200, "application/json", lent, sizeof lent - 1, NULL,
                           NULL};
  memset(&reply, 0, sizeof reply);
  reply.head.is_keep_alive = true;
  sc_portal_reply_from_setup(&reply, &answer);
  lent[2] = 'L';
  pull_whole_reply(&reply, text, sizeof text);
  CHECK(status_of(text) == 200);
  CHECK(has(text, "Content-Type: application/json\r\n"));
  CHECK(has(text, "Content-Length: 10\r\n"));
  check_closed_and_not_stored(text);
  CHECK(strcmp(body_of(text), "{\"Lent\":1}") == 0);
  sc_setup_reply to_the_page = {302, "text/plain", NULL,
                                0,   NULL,         "http://192.168.4.1/setup"};
  sc_portal_reply_from_setup(&reply, &to_the_page);
  pull_whole_reply(&reply, text, sizeof text);
  check_sent_to_the_portal_page(text);
  CHECK(strcmp(body_of(text), "") == 0);
  sc_setup_reply page = {200,
                         "text/html; charset=utf-8",
                         sc_portal_page_gzip,
                         sc_portal_page_gzip_bytes,
                         "gzip",
                         NULL};
  sc_portal_reply_from_setup(&reply, &page);
  pull_whole_reply(&reply, text, sizeof text);
  CHECK(has(text, "Content-Encoding: gzip\r\n"));
  CHECK(has(text, "Location:") == false);
}

int main(void) {
  test_ap_address_request_reaches_the_portal_page();
  test_any_host_on_the_ap_lands_on_setup();
  test_station_address_request_gets_a_302_to_https();
  test_the_longest_redirect_fits_the_port_80_buffers();
  test_portal_off_ap_address_gets_a_302();
  test_a_join_body_over_1024_bytes_is_refused();
  test_a_chunked_body_is_refused();
  test_a_trickling_client_is_closed_10_s_after_its_exchange_began();
  test_query_strings_reach_sc_setup();
  test_a_slow_port_80_reply_keeps_its_own_setup_answer();
  test_the_setup_reply_is_mapped_and_borrowed_not_copied();
  return TEST_DONE();
}
