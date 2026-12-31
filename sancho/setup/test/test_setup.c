/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_config.h"
#include "sc_portal_page.h"
#include "sc_setup.h"
#include "test/flash_ram.h"
#include "test/ftest.h"

#define AP "192.168.4.1"
#define FINGERPRINT \
  "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
#define GZIP_MAGIC_FIRST 0x1f
#define GZIP_MAGIC_SECOND 0x8b
#define CONTROL_ESCAPED_TO_SIX_BYTES 0x01

typedef struct script {
  sc_setup_network raw_networks[SC_SETUP_SCAN_MAX];
  uint32_t raw_network_count;
  bool is_scan_busy;
  bool is_scan_refused;
  bool is_results_failing;
  bool is_join_refused;
  bool is_random_failing;
  sc_setup_join join_poll_answer;
  sc_setup_reason join_poll_reason;
  uint8_t join_poll_ipv4[4];
  uint32_t scan_starts;
  uint32_t join_starts;
  char joined_ssid[64];
  char joined_psk[80];
  uint32_t ap_closes;
} script;

static script g_script;
static flash_ram g_ram;
static sc_flash g_flash;
static sc_setup g_setup;
static sc_setup_device g_device;
static sc_setup_reply g_reply;
static char g_body[64 * 1024];

static int32_t scan_start(void* ctx) {
  script* s = ctx;
  if(s->is_scan_refused) return -1;
  s->scan_starts++;
  return 0;
}

static int32_t scan_results(void* ctx, sc_setup_network* out, uint32_t capacity,
                            bool* is_busy) {
  script* s = ctx;
  if(s->is_results_failing) return -1;
  uint32_t count = s->raw_network_count;
  if(count > capacity) count = capacity;
  memcpy(out, s->raw_networks, count * sizeof *out);
  *is_busy = s->is_scan_busy;
  return (int32_t)count;
}

static int32_t join_start(void* ctx, const char* ssid, const char* psk) {
  script* s = ctx;
  if(s->is_join_refused) return -1;
  s->join_starts++;
  snprintf(s->joined_ssid, sizeof s->joined_ssid, "%s", ssid);
  snprintf(s->joined_psk, sizeof s->joined_psk, "%s", psk);
  return 0;
}

static sc_setup_join join_poll(void* ctx, sc_setup_reason* reason,
                               uint8_t ipv4[4]) {
  script* s = ctx;
  *reason = s->join_poll_reason;
  memcpy(ipv4, s->join_poll_ipv4, 4);
  return s->join_poll_answer;
}

static void ap_close(void* ctx) {
  script* s = ctx;
  s->ap_closes++;
}

static int32_t fill_counting_bytes(void* ctx, uint8_t* out, uint32_t length) {
  script* s = ctx;
  if(s->is_random_failing) return -1;
  for(uint32_t i = 0; i < length; i++) out[i] = (uint8_t)i;
  return 0;
}

static const sc_setup_radio g_radio = {
  scan_start, scan_results,        join_start, join_poll,
  ap_close,   fill_counting_bytes, &g_script};

static void add_network(const char* ssid, int16_t rssi, sc_setup_auth auth) {
  sc_setup_network* network =
    &g_script.raw_networks[g_script.raw_network_count];
  memset(network, 0, sizeof *network);
  snprintf(network->ssid, sizeof network->ssid, "%s", ssid);
  network->rssi_dbm = rssi;
  network->auth = auth;
  g_script.raw_network_count++;
}

static void fresh(void) {
  memset(&g_script, 0, sizeof g_script);
  g_script.join_poll_answer = SC_SETUP_JOIN_BUSY;
  flash_ram_init(&g_ram, &g_flash);
  memset(&g_device, 0, sizeof g_device);
  memcpy(g_device.unique_id_last_4_hex_upper, "1A2B", 5);
  memcpy(g_device.ap_ssid, "Scanner-1A2B", sizeof "Scanner-1A2B");
  g_device.kind = SC_SETUP_SELF_FLASHED;
  memcpy(g_device.certificate_sha256_hex_or_empty, FINGERPRINT, 65);
  CHECK(sc_setup_init(&g_setup, &g_flash, &g_radio, &g_device) == 0);
}

static uint16_t ask_host(const char* method, const char* host, const char* path,
                         const char* body) {
  uint32_t length = body == NULL ? 0 : (uint32_t)strlen(body);
  memset(&g_reply, 0x55, sizeof g_reply);
  sc_setup_handle(&g_setup, method, host, path, body, length, &g_reply);
  CHECK(g_reply.body_length < sizeof g_body);
  uint32_t length_kept = g_reply.body_length < sizeof g_body
                           ? g_reply.body_length
                           : (uint32_t)sizeof g_body - 1;
  if(length_kept > 0) CHECK(g_reply.body != NULL);
  if(length_kept > 0) memcpy(g_body, g_reply.body, length_kept);
  g_body[length_kept] = 0;
  return g_reply.status;
}

static uint16_t ask(const char* method, const char* path, const char* body) {
  return ask_host(method, AP, path, body);
}

static bool answers(const char* method, const char* path, const char* body,
                    uint16_t status, const char* expected) {
  uint16_t got = ask(method, path, body);
  if(got != status || strcmp(g_body, expected) != 0) {
    fprintf(stderr, "%s %s: %u %s\n  want %u %s\n", method, path, got, g_body,
            status, expected);
    return false;
  }
  return true;
}

static bool starts_with(const char* text, const char* start) {
  return strncmp(text, start, strlen(start)) == 0;
}

static bool is_flash_untouched(void) {
  return g_ram.program_calls == 0 && g_ram.erase_calls == 0;
}

static void test_init(void) {
  fresh();
  CHECK(sc_setup_has_network(&g_setup) == false);
  CHECK(sc_setup_saved_config(&g_setup) == NULL);
  CHECK(sc_setup_is_ap_closed(&g_setup) == false);
  sc_setup other;
  CHECK(sc_setup_init(&other, NULL, &g_radio, &g_device) == -1);
  CHECK(sc_setup_init(&other, &g_flash, NULL, &g_device) == -1);
  CHECK(sc_setup_init(&other, &g_flash, &g_radio, NULL) == -1);
  sc_flash tiny = g_flash;
  tiny.sector_multiple_region_bytes = 4096;
  CHECK(sc_setup_init(&other, &tiny, &g_radio, &g_device) == -1);
  sc_setup_radio half = g_radio;
  half.fill_random = NULL;
  CHECK(sc_setup_init(&other, &g_flash, &half, &g_device) == -1);
  CHECK(is_flash_untouched());
}

static void check_redirected_any_path_and_method(const char* host) {
  CHECK(ask_host("GET", host, "/hotspot-detect.html", NULL) == 302);
  CHECK(strcmp(g_reply.location, "http://192.168.4.1/setup") == 0);
  CHECK(g_reply.body_length == 0);
  CHECK(g_reply.content_encoding == NULL);
  CHECK(ask_host("POST", host, "/setup/done", NULL) == 302);
}

static void test_os_probes_typed_names_and_no_host_go_to_the_portal(void) {
  fresh();
  static const char* hosts[] = {"captive.apple.com",
                                "connectivitycheck.gstatic.com",
                                "www.msftconnecttest.com",
                                "scanner.local",
                                "192.168.4.2",
                                "192.168.4.10",
                                "",
                                NULL};
  for(uint32_t i = 0; i < sizeof hosts / sizeof hosts[0]; i++) {
    check_redirected_any_path_and_method(hosts[i]);
  }
}

static void test_ap_with_the_default_port_is_the_ap(void) {
  CHECK(ask_host("GET", AP ":80", "/setup/status", NULL) == 200);
  CHECK(g_reply.location == NULL);
  CHECK(ask_host("GET", AP ":8080", "/setup/status", NULL) == 302);
}

static void test_root_on_the_ap_goes_to_the_portal(void) {
  CHECK(ask("GET", "/", NULL) == 302);
  CHECK(strcmp(g_reply.location, "http://192.168.4.1/setup") == 0);
}

static void test_page(void) {
  fresh();
  CHECK(ask("GET", "/setup", NULL) == 200);
  CHECK(strcmp(g_reply.content_type, "text/html; charset=utf-8") == 0);
  CHECK(strcmp(g_reply.content_encoding, "gzip") == 0);
  CHECK(g_reply.location == NULL);
  CHECK(g_reply.body == sc_portal_page_gzip);
  CHECK(g_reply.body_length == sc_portal_page_gzip_bytes);
  CHECK(sc_portal_page_gzip_bytes > 1000);
  CHECK(sc_portal_page_gzip[0] == GZIP_MAGIC_FIRST &&
        sc_portal_page_gzip[1] == GZIP_MAGIC_SECOND);
  CHECK(ask("GET", "/setup?from=probe", NULL) == 200);
  CHECK(
    answers("POST", "/setup", NULL, 405, "{\"error\":\"method not allowed\"}"));
  CHECK(answers("GET", "/setup/", NULL, 404, "{\"error\":\"not found\"}"));
  CHECK(
    answers("GET", "/setup/statusx", NULL, 404, "{\"error\":\"not found\"}"));
  CHECK(answers("GET", "/setup/join", NULL, 405,
                "{\"error\":\"method not allowed\"}"));
  CHECK(answers("DELETE", "/setup/status", NULL, 405,
                "{\"error\":\"method not allowed\"}"));
  CHECK(answers("GET", "/setup/done", NULL, 405,
                "{\"error\":\"method not allowed\"}"));
  CHECK(answers("POST", "/setup/status", NULL, 405,
                "{\"error\":\"method not allowed\"}"));
  CHECK(strcmp(g_reply.content_type, "application/json") == 0);
  CHECK(is_flash_untouched());
}

static void test_microcode_route_is_never_the_portals(void) {
  fresh();
  CHECK(
    answers("GET", "/setup/microcode", NULL, 404, "{\"error\":\"not found\"}"));
}

static void test_scan_start_and_a_busy_radio(void) {
  fresh();
  CHECK(answers("GET", "/setup/scan", NULL, 200,
                "{\"busy\":false,\"networks\":[]}"));
  CHECK(answers("POST", "/setup/scan", NULL, 202, "{\"busy\":true}"));
  CHECK(g_script.scan_starts == 1);
  g_script.is_scan_refused = true;
  CHECK(
    answers("POST", "/setup/scan", NULL, 503, "{\"error\":\"radio busy\"}"));
  g_script.is_results_failing = true;
  CHECK(answers("GET", "/setup/scan", NULL, 503, "{\"error\":\"radio busy\"}"));
  g_script.is_results_failing = false;
}

static void test_scan_list_strongest_per_ssid_without_hidden_or_non_utf8(void) {
  add_network("Weak", -88, SC_SETUP_AUTH_WPA);
  add_network("Home", -70, SC_SETUP_AUTH_WPA2);
  add_network("", -40, SC_SETUP_AUTH_WPA2);
  add_network("Caf\xc3\xa9 \"Libre\"", -61, SC_SETUP_AUTH_OPEN);
  add_network("Home", -48, SC_SETUP_AUTH_WPA2);
  add_network("Bad\xff", -50, SC_SETUP_AUTH_WPA2);
  add_network("Neighbour", -61, SC_SETUP_AUTH_WPA3);
  add_network("Home", -80, SC_SETUP_AUTH_WPA2);
  g_script.is_scan_busy = true;
  CHECK(answers("GET", "/setup/scan", NULL, 200,
                "{\"busy\":true,\"networks\":["
                "{\"ssid\":\"Home\",\"rssi\":-48,\"auth\":\"wpa2\"},"
                "{\"ssid\":\"Caf\xc3\xa9 \\\"Libre\\\"\",\"rssi\":-61,"
                "\"auth\":\"open\"},"
                "{\"ssid\":\"Neighbour\",\"rssi\":-61,\"auth\":\"wpa3\"},"
                "{\"ssid\":\"Weak\",\"rssi\":-88,\"auth\":\"wpa\"}]}"));
  g_script.is_scan_busy = false;
  CHECK(ask("GET", "/setup/scan", NULL) == 200);
  CHECK(starts_with(g_body, "{\"busy\":false,"));
}

static void test_scan_list_escapes_control_characters(void) {
  fresh();
  add_network("tab\there\x7f", -50, SC_SETUP_AUTH_WPA2);
  CHECK(answers("GET", "/setup/scan", NULL, 200,
                "{\"busy\":false,\"networks\":[{\"ssid\":"
                "\"tab\\u0009here\\u007f\",\"rssi\":-50,\"auth\":\"wpa2\"}]}"));
}

static void test_full_scan_list_cut_at_a_whole_entry_keeps_the_strongest(void) {
  fresh();
  for(uint32_t i = 0; i < SC_SETUP_SCAN_MAX; i++) {
    char ssid[33];
    memset(ssid, CONTROL_ESCAPED_TO_SIX_BYTES, 32);
    ssid[32] = 0;
    ssid[0] = (char)('A' + i);
    add_network(ssid, (int16_t)(-30 - (int16_t)i), SC_SETUP_AUTH_WPA2);
  }
  CHECK(ask("GET", "/setup/scan", NULL) == 200);
  uint32_t length = g_reply.body_length;
  CHECK(length <= SC_SETUP_REPLY_MAX);
  CHECK(strcmp(g_body + length - 3, "}]}") == 0);
  CHECK(strstr(g_body, "\"rssi\":-30,") != NULL);
  CHECK(strstr(g_body, "\"rssi\":-53,") == NULL);
  CHECK(is_flash_untouched());
}

static void refuse_join(const char* body, const char* error) {
  char expected[256];
  snprintf(expected, sizeof expected, "{\"error\":\"%s\"}", error);
  CHECK(answers("POST", "/setup/join", body, 400, expected));
}

static void test_join_refusals(void) {
  static const char bad_json[] =
    "bad JSON: {\\\"ssid\\\":..,\\\"psk\\\":..[,\\\"name\\\":..]}";
  static const char ssid_too_long[] =
    "ssid: over the limit of 32; accented letters, other alphabets and emoji "
    "count as 2 or more";
  static const char bad_psk[] =
    "psk: 8 to 63 printable ASCII characters, or empty for an open network";
  static const char name_too_long[] =
    "name: over the limit of 32; accented letters, other alphabets and emoji "
    "count as 2 or more";
  fresh();
  refuse_join("", bad_json);
  refuse_join(NULL, bad_json);
  refuse_join("[]", bad_json);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"12345678\"", bad_json);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"12345678\"} x", bad_json);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"12345678\",}", bad_json);
  refuse_join("{\"ssid\":\"Home\" \"psk\":\"12345678\"}", bad_json);
  refuse_join("{\"ssid\":7,\"psk\":\"12345678\"}", bad_json);
  refuse_join("{\"ssid\":null,\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"Ho\nme\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"Ho\\u0000me\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"Ho\\xme\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"\\ud83d\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"\\ude00\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"Bad\xff\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"Home\"}",
              "psk missing (\\\"\\\" for an open network)");
  refuse_join("{\"psk\":\"12345678\"}", "ssid missing");
  refuse_join("{}", "ssid missing");
  refuse_join("{\"ssid\":\"\",\"psk\":\"\"}", "ssid: empty");
  refuse_join("{\"ssid\":\"123456789012345678901234567890123\",\"psk\":\"\"}",
              ssid_too_long);
  static const char eleven_euro_signs_33_bytes[] =
    "{\"ssid\":\"\\u20ac\\u20ac\\u20ac\\u20ac\\u20ac\\u20ac\\u20ac"
    "\\u20ac\\u20ac\\u20ac\\u20ac\",\"psk\":\"\"}";
  refuse_join(eleven_euro_signs_33_bytes, ssid_too_long);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"1234567\"}", bad_psk);
  refuse_join(
    "{\"ssid\":\"Home\",\"psk\":\"123456789012345678901234567890"
    "1234567890123456789012345678901234\"}",
    bad_psk);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"p\\u00e4ssword\"}", bad_psk);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"pass\\tword\"}", bad_psk);
  refuse_join(
    "{\"ssid\":\"Home\",\"psk\":\"\",\"name\":"
    "\"123456789012345678901234567890123\"}",
    name_too_long);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"\",\"name\":\"two\\nlines\"}",
              "name: no control characters");
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"\",\"mode\":\"x\"}",
              "unknown key: ssid, psk and name only");
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"\",\"averyveryverylongkey\":\"x\"}",
              "unknown key: ssid, psk and name only");
  refuse_join("{\"ssid\":\"Home\",\"ssid\":\"Away\",\"psk\":\"\"}",
              "repeated key");
  char huge[SC_SETUP_BODY_MAX + 64];
  memset(huge, ' ', sizeof huge - 1);
  huge[sizeof huge - 1] = 0;
  memcpy(huge, "{\"ssid\":\"Home\",\"psk\":\"\"}", 24);
  refuse_join(huge, "body: at most 1024 bytes");
  CHECK(g_script.join_starts == 0);
  CHECK(answers("GET", "/setup/status", NULL, 200,
                "{\"state\":\"idle\",\"reason\":null,\"ip\":null,"
                "\"device\":\"Scanner-1A2B\",\"kind\":\"self-flashed\","
                "\"url\":null,\"fingerprint\":\"" FINGERPRINT "\"}"));
  CHECK(is_flash_untouched());
}

static void test_join_refuses_overlong_surrogate_and_past_max_utf8(void) {
  static const char bad_json[] =
    "bad JSON: {\\\"ssid\\\":..,\\\"psk\\\":..[,\\\"name\\\":..]}";
  fresh();
  refuse_join("{\"ssid\":\"\xc0\xaf\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"\xed\xa0\x80\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"\xf4\x90\x80\x80\",\"psk\":\"\"}", bad_json);
  refuse_join("{\"ssid\":\"\xe2\x82\",\"psk\":\"\"}", bad_json);
  CHECK(g_script.join_starts == 0);
}

static void test_join_decodes_escapes_keeps_utf8_and_allows_spaces(void) {
  fresh();
  CHECK(answers("POST", "/setup/join",
                " { \"ssid\" : \"Caf\\u00e9 \\\"A\\\\B\\\"\\/\\ud83d\\ude00\" ,"
                " \"psk\":\"correct horse\", \"name\":\"Dunkelkammer \xc3\xa4\""
                " } ",
                202, "{\"state\":\"joining\"}"));
  CHECK(strcmp(g_script.joined_ssid, "Caf\xc3\xa9 \"A\\B\"/\xf0\x9f\x98\x80") ==
        0);
  CHECK(strcmp(g_script.joined_psk, "correct horse") == 0);
  CHECK(strlen(g_script.joined_ssid) == 16);
}

static void test_join_open_network_with_a_32_byte_ssid_and_no_name(void) {
  CHECK(answers("POST", "/setup/join",
                "{\"psk\":\"\",\"ssid\":\"12345678901234567890123456789012\"}",
                202, "{\"state\":\"joining\"}"));
  CHECK(strcmp(g_script.joined_psk, "") == 0);
  CHECK(g_script.join_starts == 2);
  g_script.is_join_refused = true;
  CHECK(answers("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}", 503,
                "{\"error\":\"radio busy\"}"));
  CHECK(is_flash_untouched());
}

#define STATUS_CONNECTED(state)                            \
  "{\"state\":\"" state                                    \
  "\",\"reason\":null,\"ip\":\"198.51.100.77\","           \
  "\"device\":\"Scanner-1A2B\",\"kind\":\"self-flashed\"," \
  "\"url\":\"https://198.51.100.77/\",\"fingerprint\":\"" FINGERPRINT "\"}"

static void connect_home(uint32_t now_ms) {
  CHECK(answers("POST", "/setup/join",
                "{\"ssid\":\"Home\",\"psk\":\"correct horse\","
                "\"name\":\"Darkroom\"}",
                202, "{\"state\":\"joining\"}"));
  sc_setup_poll(&g_setup, now_ms);
  CHECK(answers("GET", "/setup/status", NULL, 200,
                "{\"state\":\"joining\",\"reason\":null,\"ip\":null,"
                "\"device\":\"Scanner-1A2B\",\"kind\":\"self-flashed\","
                "\"url\":null,\"fingerprint\":\"" FINGERPRINT "\"}"));
  g_script.join_poll_answer = SC_SETUP_JOIN_CONNECTED;
  g_script.join_poll_ipv4[0] = 198;
  g_script.join_poll_ipv4[1] = 51;
  g_script.join_poll_ipv4[2] = 100;
  g_script.join_poll_ipv4[3] = 77;
  sc_setup_poll(&g_setup, now_ms + 1500);
  CHECK(
    answers("GET", "/setup/status", NULL, 200, STATUS_CONNECTED("connected")));
}

static void check_retry_starts_clean(void) {
  g_script.join_poll_answer = SC_SETUP_JOIN_BUSY;
  CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") == 202);
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body, "{\"state\":\"joining\",\"reason\":null,"));
}

static void test_join_failures_say_their_reason_and_refuse_done(void) {
  static const struct {
    sc_setup_reason reason;
    const char* word;
  } outcomes[] = {{SC_SETUP_REASON_PASSWORD, "password"},
                  {SC_SETUP_REASON_NO_NETWORK, "no_network"},
                  {SC_SETUP_REASON_NO_DHCP, "no_dhcp"},
                  {SC_SETUP_REASON_TIMEOUT, "timeout"},
                  {SC_SETUP_REASON_OTHER, "other"},
                  {SC_SETUP_REASON_NONE, "other"}};
  for(uint32_t i = 0; i < sizeof outcomes / sizeof outcomes[0]; i++) {
    fresh();
    CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") ==
          202);
    g_script.join_poll_answer = SC_SETUP_JOIN_FAILED;
    g_script.join_poll_reason = outcomes[i].reason;
    sc_setup_poll(&g_setup, 5);
    char expected[512];
    snprintf(expected, sizeof expected,
             "{\"state\":\"failed\",\"reason\":\"%s\",\"ip\":null,"
             "\"device\":\"Scanner-1A2B\",\"kind\":\"self-flashed\","
             "\"url\":null,\"fingerprint\":\"" FINGERPRINT "\"}",
             outcomes[i].word);
    CHECK(answers("GET", "/setup/status", NULL, 200, expected));
    CHECK(answers("POST", "/setup/done", NULL, 409,
                  "{\"error\":\"not connected\"}"));
    check_retry_starts_clean();
  }
}

static void test_link_lost_before_done_fails_the_join(void) {
  fresh();
  connect_home(100);
  g_script.join_poll_answer = SC_SETUP_JOIN_FAILED;
  g_script.join_poll_reason = SC_SETUP_REASON_NO_NETWORK;
  sc_setup_poll(&g_setup, 2000);
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body,
                    "{\"state\":\"failed\",\"reason\":\"no_network\","
                    "\"ip\":null,"));
  CHECK(is_flash_untouched());
}

static void test_join_times_out_after_30_s_also_across_the_clock_wrap(void) {
  static const uint32_t starts[] = {1000, 0xFFFFF000u};
  for(uint32_t i = 0; i < 2; i++) {
    fresh();
    uint32_t start = starts[i];
    CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") ==
          202);
    sc_setup_poll(&g_setup, start);
    sc_setup_poll(&g_setup, start + SC_SETUP_JOIN_TIMEOUT_MS - 1);
    CHECK(ask("GET", "/setup/status", NULL) == 200);
    CHECK(starts_with(g_body, "{\"state\":\"joining\""));
    sc_setup_poll(&g_setup, start + SC_SETUP_JOIN_TIMEOUT_MS);
    CHECK(ask("GET", "/setup/status", NULL) == 200);
    CHECK(starts_with(g_body, "{\"state\":\"failed\",\"reason\":\"timeout\""));
  }
}

static void test_new_join_restarts_the_timeout_clock(void) {
  fresh();
  CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") == 202);
  sc_setup_poll(&g_setup, 0);
  sc_setup_poll(&g_setup, 20000);
  CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") == 202);
  sc_setup_poll(&g_setup, 25000);
  sc_setup_poll(&g_setup, 50000);
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body, "{\"state\":\"joining\""));
  sc_setup_poll(&g_setup, 55000);
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body, "{\"state\":\"failed\""));
}

static const char g_done_answer[] =
  "{\"url\":\"https://198.51.100.77/\",\"fingerprint\":\"" FINGERPRINT
  "\",\"pairing\":\"000102030405060708090a0b0c0d0e0f"
  "101112131415161718191a1b1c1d1e1f\"}";
static uint32_t g_programs_after_done;

static void test_nothing_on_flash_until_done(void) {
  fresh();
  CHECK(
    answers("POST", "/setup/done", NULL, 409, "{\"error\":\"not connected\"}"));
  connect_home(100);
  CHECK(is_flash_untouched());
}

static void test_done_writes_network_name_and_pairing_secret(void) {
  CHECK(answers("POST", "/setup/done", NULL, 200, g_done_answer));
  CHECK(strcmp(g_reply.content_type, "application/json") == 0);
  CHECK(g_ram.has_overprogram == false);
  g_programs_after_done = g_ram.program_calls;
  CHECK(g_programs_after_done > 0);
  sc_config saved;
  CHECK(sc_config_load(&g_flash, &saved) == SC_CONFIG_FOUND);
  CHECK(saved.network_count == 1);
  CHECK(strcmp(saved.networks[0].ssid, "Home") == 0);
  CHECK(strcmp(saved.networks[0].psk, "correct horse") == 0);
  CHECK(strcmp(saved.name, "Darkroom") == 0);
  for(uint32_t i = 0; i < SC_CONFIG_PAIRING_BYTES; i++)
    CHECK(saved.pairing_secret[i] == i);
  CHECK(sc_setup_has_network(&g_setup));
  CHECK(strcmp(sc_setup_saved_config(&g_setup)->networks[0].ssid, "Home") == 0);
}

static void test_done_again_gives_the_same_answer_and_writes_nothing(void) {
  CHECK(answers("POST", "/setup/done", NULL, 200, g_done_answer));
  CHECK(g_ram.program_calls == g_programs_after_done);
  CHECK(answers("GET", "/setup/status", NULL, 200, STATUS_CONNECTED("done")));
  CHECK(answers("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}", 409,
                "{\"error\":\"setup is done\"}"));
}

static void test_ap_closes_once_close_after_ms_after_first_poll_saw_done(void) {
  sc_setup_poll(&g_setup, 5000);
  sc_setup_poll(&g_setup, 5000 + SC_SETUP_CLOSE_AFTER_MS - 1);
  CHECK(g_script.ap_closes == 0);
  CHECK(sc_setup_is_ap_closed(&g_setup) == false);
  sc_setup_poll(&g_setup, 5000 + SC_SETUP_CLOSE_AFTER_MS);
  CHECK(g_script.ap_closes == 1);
  CHECK(sc_setup_is_ap_closed(&g_setup));
  sc_setup_poll(&g_setup, 60000);
  CHECK(g_script.ap_closes == 1);
}

static void test_done_without_random_numbers_writes_nothing(void) {
  fresh();
  connect_home(0);
  g_script.is_random_failing = true;
  CHECK(answers("POST", "/setup/done", NULL, 500,
                "{\"error\":\"no random numbers\"}"));
  CHECK(is_flash_untouched());
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body, "{\"state\":\"connected\""));
}

static void test_done_flash_failure_stays_connected_and_retry_works(void) {
  g_script.is_random_failing = false;
  g_ram.programs_before_cut_or_no_cut = 0;
  CHECK(answers("POST", "/setup/done", NULL, 500,
                "{\"error\":\"flash write failed\"}"));
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body, "{\"state\":\"connected\""));
  CHECK(sc_setup_has_network(&g_setup) == false);
  flash_ram_reboot(&g_ram);
  CHECK(ask("POST", "/setup/done", NULL) == 200);
  sc_config saved;
  CHECK(sc_config_load(&g_flash, &saved) == SC_CONFIG_FOUND);
  CHECK(strcmp(saved.networks[0].ssid, "Home") == 0);
}

static void test_saved_networks_stay_behind_the_new_one_and_name_stays(void) {
  fresh();
  sc_config before;
  memset(&before, 0, sizeof before);
  CHECK(sc_config_add_network(&before, "Old", "old-password") == 0);
  CHECK(sc_config_add_network(&before, "Home", "previous-pass") == 0);
  memcpy(before.name, "Lab", 4);
  CHECK(sc_config_save(&g_flash, &before) == 0);
  CHECK(sc_setup_init(&g_setup, &g_flash, &g_radio, &g_device) == 0);
  CHECK(sc_setup_has_network(&g_setup));
  const sc_config* saved = sc_setup_saved_config(&g_setup);
  CHECK(saved != NULL && saved->network_count == 2);
  CHECK(strcmp(saved->networks[0].ssid, "Home") == 0);

  CHECK(ask("POST", "/setup/join",
            "{\"ssid\":\"Studio\",\"psk\":\"studio-pass\",\"name\":\"\"}") ==
        202);
  g_script.join_poll_answer = SC_SETUP_JOIN_CONNECTED;
  g_script.join_poll_ipv4[0] = 203;
  g_script.join_poll_ipv4[1] = 0;
  g_script.join_poll_ipv4[2] = 113;
  g_script.join_poll_ipv4[3] = 9;
  sc_setup_poll(&g_setup, 0);
  CHECK(ask("POST", "/setup/done", NULL) == 200);
  CHECK(starts_with(g_body, "{\"url\":\"https://203.0.113.9/\","));
  sc_config after;
  CHECK(sc_config_load(&g_flash, &after) == SC_CONFIG_FOUND);
  CHECK(after.network_count == 3);
  CHECK(strcmp(after.networks[0].ssid, "Studio") == 0);
  CHECK(strcmp(after.networks[1].ssid, "Home") == 0);
  CHECK(strcmp(after.networks[2].ssid, "Old") == 0);
  CHECK(strcmp(after.name, "Lab") == 0);
}

static void test_device_read_at_every_request_licensed_has_no_fingerprint(
  void) {
  fresh();
  g_device.kind = SC_SETUP_LICENSED;
  g_device.certificate_sha256_hex_or_empty[0] = 0;
  CHECK(answers("GET", "/setup/status", NULL, 200,
                "{\"state\":\"idle\",\"reason\":null,\"ip\":null,"
                "\"device\":\"Scanner-1A2B\",\"kind\":\"licensed\","
                "\"url\":null,\"fingerprint\":null}"));
  CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") == 202);
  g_script.join_poll_answer = SC_SETUP_JOIN_CONNECTED;
  g_script.join_poll_ipv4[0] = 198;
  g_script.join_poll_ipv4[1] = 51;
  g_script.join_poll_ipv4[2] = 100;
  g_script.join_poll_ipv4[3] = 77;
  sc_setup_poll(&g_setup, 0);
  CHECK(answers("POST", "/setup/done", NULL, 200,
                "{\"url\":\"https://198.51.100.77/\",\"fingerprint\":null,"
                "\"pairing\":\"000102030405060708090a0b0c0d0e0f"
                "101112131415161718191a1b1c1d1e1f\"}"));
}

int main(void) {
  test_init();
  test_os_probes_typed_names_and_no_host_go_to_the_portal();
  test_ap_with_the_default_port_is_the_ap();
  test_root_on_the_ap_goes_to_the_portal();
  test_page();
  test_microcode_route_is_never_the_portals();
  test_scan_start_and_a_busy_radio();
  test_scan_list_strongest_per_ssid_without_hidden_or_non_utf8();
  test_scan_list_escapes_control_characters();
  test_full_scan_list_cut_at_a_whole_entry_keeps_the_strongest();
  test_join_refusals();
  test_join_refuses_overlong_surrogate_and_past_max_utf8();
  test_join_decodes_escapes_keeps_utf8_and_allows_spaces();
  test_join_open_network_with_a_32_byte_ssid_and_no_name();
  test_join_failures_say_their_reason_and_refuse_done();
  test_link_lost_before_done_fails_the_join();
  test_join_times_out_after_30_s_also_across_the_clock_wrap();
  test_new_join_restarts_the_timeout_clock();
  test_nothing_on_flash_until_done();
  test_done_writes_network_name_and_pairing_secret();
  test_done_again_gives_the_same_answer_and_writes_nothing();
  test_ap_closes_once_close_after_ms_after_first_poll_saw_done();
  test_done_without_random_numbers_writes_nothing();
  test_done_flash_failure_stays_connected_and_retry_works();
  test_saved_networks_stay_behind_the_new_one_and_name_stays();
  test_device_read_at_every_request_licensed_has_no_fingerprint();
  return TEST_DONE();
}
