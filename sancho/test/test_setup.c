/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_setup: every portal route of plan S3 with its answers pinned as
 * text, the captive redirect, the join body's strict reading, the
 * join's outcomes and timeout, nothing on flash before /setup/done,
 * the record it writes, the AP closing 10 s later. A scripted radio
 * and a RAM flash (flash_ram.h). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_config.h"
#include "sc_portal.h"
#include "sc_setup.h"
#include "test/flash_ram.h"
#include "test/ftest.h"

#define AP "192.168.4.1"
#define FINGERPRINT \
  "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"

/* What the scripted radio does and saw. */
typedef struct script {
  /* the raw scan scan_results hands over */
  sc_setup_network networks[SC_SETUP_SCAN_MAX];
  uint32_t network_count;
  /* scan_results' busy flag */
  bool is_scan_busy;
  /* scan_start, scan_results, join_start, fill_random refuse */
  bool is_scan_refused;
  bool is_results_failing;
  bool is_join_refused;
  bool is_random_failing;
  /* what join_poll answers */
  sc_setup_join join;
  sc_setup_reason reason;
  uint8_t ipv4[4];
  /* what it was asked */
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
/* the last reply's body as text (the page is the longest) */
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
  uint32_t count = s->network_count;
  if(count > capacity) count = capacity;
  memcpy(out, s->networks, count * sizeof *out);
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
  *reason = s->reason;
  memcpy(ipv4, s->ipv4, 4);
  return s->join;
}

static void ap_close(void* ctx) {
  script* s = ctx;
  s->ap_closes++;
}

/* 0x00, 0x01, ... : a pairing secret the test can pin */
static int32_t fill_random(void* ctx, uint8_t* out, uint32_t length) {
  script* s = ctx;
  if(s->is_random_failing) return -1;
  for(uint32_t i = 0; i < length; i++) out[i] = (uint8_t)i;
  return 0;
}

static const sc_setup_radio g_radio = {scan_start, scan_results, join_start,
                                       join_poll,  ap_close,     fill_random,
                                       &g_script};

static void add_network(const char* ssid, int16_t rssi, sc_setup_auth auth) {
  sc_setup_network* network = &g_script.networks[g_script.network_count];
  memset(network, 0, sizeof *network);
  snprintf(network->ssid, sizeof network->ssid, "%s", ssid);
  network->rssi = rssi;
  network->auth = auth;
  g_script.network_count++;
}

/* A fresh unit: erased flash, idle radio, a self-flashed device. */
static void fresh(void) {
  memset(&g_script, 0, sizeof g_script);
  g_script.join = SC_SETUP_JOIN_BUSY;
  flash_ram_init(&g_ram, &g_flash);
  memset(&g_device, 0, sizeof g_device);
  memcpy(g_device.id, "1A2B", 5);
  memcpy(g_device.ap_ssid, "Sancho-1A2B", 12);
  g_device.kind = SC_SETUP_SELF_FLASHED;
  memcpy(g_device.fingerprint, FINGERPRINT, 65);
  CHECK(sc_setup_init(&g_setup, &g_flash, &g_radio, &g_device) == 0);
}

/* One request to the AP; returns the status, g_body the body. */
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

/* status and body both as expected */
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
  return g_ram.programs == 0 && g_ram.erases == 0;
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
  tiny.size = 4096;
  CHECK(sc_setup_init(&other, &tiny, &g_radio, &g_device) == -1);
  sc_setup_radio half = g_radio;
  half.fill_random = NULL;
  CHECK(sc_setup_init(&other, &g_flash, &half, &g_device) == -1);
  CHECK(is_flash_untouched());
}

static void test_redirect(void) {
  fresh();
  /* iOS, Android, Windows probes, a name typed in, no Host at all */
  static const char* hosts[] = {"captive.apple.com",
                                "connectivitycheck.gstatic.com",
                                "www.msftconnecttest.com",
                                "sancho.local",
                                "192.168.4.2",
                                "192.168.4.10",
                                "",
                                NULL};
  for(uint32_t i = 0; i < sizeof hosts / sizeof hosts[0]; i++) {
    CHECK(ask_host("GET", hosts[i], "/hotspot-detect.html", NULL) == 302);
    CHECK(strcmp(g_reply.location, "http://192.168.4.1/setup") == 0);
    CHECK(g_reply.body_length == 0);
    CHECK(g_reply.content_encoding == NULL);
    /* any path and method, the portal's own too */
    CHECK(ask_host("POST", hosts[i], "/setup/done", NULL) == 302);
  }
  /* the AP with the default port is the AP */
  CHECK(ask_host("GET", AP ":80", "/setup/status", NULL) == 200);
  CHECK(g_reply.location == NULL);
  CHECK(ask_host("GET", AP ":8080", "/setup/status", NULL) == 302);
  /* "/" on the AP: the portal */
  CHECK(ask("GET", "/", NULL) == 302);
  CHECK(strcmp(g_reply.location, "http://192.168.4.1/setup") == 0);
}

static void test_page(void) {
  fresh();
  CHECK(ask("GET", "/setup", NULL) == 200);
  CHECK(strcmp(g_reply.content_type, "text/html; charset=utf-8") == 0);
  CHECK(strcmp(g_reply.content_encoding, "gzip") == 0);
  CHECK(g_reply.location == NULL);
  CHECK(g_reply.body == sc_portal_page);
  CHECK(g_reply.body_length == sc_portal_page_bytes);
  CHECK(sc_portal_page_bytes > 1000);
  /* gzip's magic */
  CHECK(sc_portal_page[0] == 0x1f && sc_portal_page[1] == 0x8b);
  CHECK(ask("GET", "/setup?from=probe", NULL) == 200);
  CHECK(
    answers("POST", "/setup", NULL, 405, "{\"error\":\"method not allowed\"}"));
  CHECK(answers("GET", "/setup/", NULL, 404, "{\"error\":\"not found\"}"));
  /* Part C's route is the main page's (plan S4), never the portal's */
  CHECK(
    answers("GET", "/setup/microcode", NULL, 404, "{\"error\":\"not found\"}"));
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

static void test_scan(void) {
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

  /* raw: duplicates, hidden, a quote and UTF-8 in names, one not
   * UTF-8 */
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

  /* control characters escaped */
  fresh();
  add_network("tab\there\x7f", -50, SC_SETUP_AUTH_WPA2);
  CHECK(answers("GET", "/setup/scan", NULL, 200,
                "{\"busy\":false,\"networks\":[{\"ssid\":"
                "\"tab\\u0009here\\u007f\",\"rssi\":-50,\"auth\":\"wpa2\"}]}"));

  /* a full scan of long, escape-heavy names: cut at a whole entry,
   * still JSON-shaped, the strongest kept */
  fresh();
  for(uint32_t i = 0; i < SC_SETUP_SCAN_MAX; i++) {
    char ssid[33];
    /* each one becomes \u0001: six bytes */
    memset(ssid, 0x01, 32);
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

/* a join body and the 400 it gets */
static void refuse_join(const char* body, const char* error) {
  char expected[256];
  snprintf(expected, sizeof expected, "{\"error\":\"%s\"}", error);
  CHECK(answers("POST", "/setup/join", body, 400, expected));
}

static void test_join_refusals(void) {
  static const char bad_json[] =
    "bad JSON: {\\\"ssid\\\":..,\\\"psk\\\":..[,\\\"name\\\":..]}";
  static const char bad_ssid[] = "ssid: 1 to 32 bytes";
  static const char bad_psk[] =
    "psk: 8 to 63 printable ASCII characters, or empty for an open network";
  static const char bad_name[] =
    "name: at most 32 bytes, no control characters";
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
  refuse_join("{\"ssid\":\"\",\"psk\":\"\"}", bad_ssid);
  refuse_join("{\"ssid\":\"123456789012345678901234567890123\",\"psk\":\"\"}",
              bad_ssid);
  /* 11 three-byte characters: 33 bytes */
  refuse_join(
    "{\"ssid\":\"\\u20ac\\u20ac\\u20ac\\u20ac\\u20ac\\u20ac\\u20ac"
    "\\u20ac\\u20ac\\u20ac\\u20ac\",\"psk\":\"\"}",
    bad_ssid);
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
    bad_name);
  refuse_join("{\"ssid\":\"Home\",\"psk\":\"\",\"name\":\"two\\nlines\"}",
              bad_name);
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
                "\"device\":\"Sancho-1A2B\",\"kind\":\"self-flashed\","
                "\"url\":null,\"fingerprint\":\"" FINGERPRINT "\"}"));
  CHECK(is_flash_untouched());
}

static void test_join_decoding(void) {
  fresh();
  /* escapes decoded to UTF-8, raw UTF-8 kept, space around tokens */
  CHECK(answers("POST", "/setup/join",
                " { \"ssid\" : \"Caf\\u00e9 \\\"A\\\\B\\\"\\/\\ud83d\\ude00\" ,"
                " \"psk\":\"correct horse\", \"name\":\"Dunkelkammer \xc3\xa4\""
                " } ",
                202, "{\"state\":\"joining\"}"));
  CHECK(strcmp(g_script.joined_ssid, "Caf\xc3\xa9 \"A\\B\"/\xf0\x9f\x98\x80") ==
        0);
  CHECK(strcmp(g_script.joined_psk, "correct horse") == 0);
  CHECK(strlen(g_script.joined_ssid) == 16);
  /* an open network; 32 bytes exactly; name absent */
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

/* the status as text, for the states that have an address */
#define STATUS_CONNECTED(state)                           \
  "{\"state\":\"" state                                   \
  "\",\"reason\":null,\"ip\":\"192.168.1.77\","           \
  "\"device\":\"Sancho-1A2B\",\"kind\":\"self-flashed\"," \
  "\"url\":\"https://192.168.1.77/\",\"fingerprint\":\"" FINGERPRINT "\"}"

static void connect_home(uint32_t now_ms) {
  CHECK(answers("POST", "/setup/join",
                "{\"ssid\":\"Home\",\"psk\":\"correct horse\","
                "\"name\":\"Darkroom\"}",
                202, "{\"state\":\"joining\"}"));
  sc_setup_poll(&g_setup, now_ms);
  CHECK(answers("GET", "/setup/status", NULL, 200,
                "{\"state\":\"joining\",\"reason\":null,\"ip\":null,"
                "\"device\":\"Sancho-1A2B\",\"kind\":\"self-flashed\","
                "\"url\":null,\"fingerprint\":\"" FINGERPRINT "\"}"));
  g_script.join = SC_SETUP_JOIN_CONNECTED;
  g_script.ipv4[0] = 192;
  g_script.ipv4[1] = 168;
  g_script.ipv4[2] = 1;
  g_script.ipv4[3] = 77;
  sc_setup_poll(&g_setup, now_ms + 1500);
  CHECK(
    answers("GET", "/setup/status", NULL, 200, STATUS_CONNECTED("connected")));
}

static void test_join_outcomes(void) {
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
    g_script.join = SC_SETUP_JOIN_FAILED;
    g_script.reason = outcomes[i].reason;
    sc_setup_poll(&g_setup, 5);
    char expected[512];
    snprintf(expected, sizeof expected,
             "{\"state\":\"failed\",\"reason\":\"%s\",\"ip\":null,"
             "\"device\":\"Sancho-1A2B\",\"kind\":\"self-flashed\","
             "\"url\":null,\"fingerprint\":\"" FINGERPRINT "\"}",
             outcomes[i].word);
    CHECK(answers("GET", "/setup/status", NULL, 200, expected));
    CHECK(answers("POST", "/setup/done", NULL, 409,
                  "{\"error\":\"not connected\"}"));
    /* a retry starts clean */
    g_script.join = SC_SETUP_JOIN_BUSY;
    CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") ==
          202);
    CHECK(ask("GET", "/setup/status", NULL) == 200);
    CHECK(starts_with(g_body, "{\"state\":\"joining\",\"reason\":null,"));
  }

  /* connected, then the link is lost before done */
  fresh();
  connect_home(100);
  g_script.join = SC_SETUP_JOIN_FAILED;
  g_script.reason = SC_SETUP_REASON_NO_NETWORK;
  sc_setup_poll(&g_setup, 2000);
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body,
                    "{\"state\":\"failed\",\"reason\":\"no_network\","
                    "\"ip\":null,"));
  CHECK(is_flash_untouched());
}

static void test_timeout(void) {
  /* the clock near its wrap: the join's 30 s run across it */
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
  /* a new join restarts the clock */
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

static void test_done(void) {
  fresh();
  CHECK(
    answers("POST", "/setup/done", NULL, 409, "{\"error\":\"not connected\"}"));
  connect_home(100);
  /* nothing on flash until done */
  CHECK(is_flash_untouched());
  static const char done[] =
    "{\"url\":\"https://192.168.1.77/\",\"fingerprint\":\"" FINGERPRINT
    "\",\"pairing\":\"000102030405060708090a0b0c0d0e0f"
    "101112131415161718191a1b1c1d1e1f\"}";
  CHECK(answers("POST", "/setup/done", NULL, 200, done));
  CHECK(strcmp(g_reply.content_type, "application/json") == 0);
  CHECK(g_ram.has_overprogram == false);
  uint32_t programs = g_ram.programs;
  CHECK(programs > 0);

  /* the record on flash */
  sc_config saved;
  CHECK(sc_config_load(&g_flash, &saved) == SC_CONFIG_FOUND);
  CHECK(saved.network_count == 1);
  CHECK(strcmp(saved.networks[0].ssid, "Home") == 0);
  CHECK(strcmp(saved.networks[0].psk, "correct horse") == 0);
  CHECK(strcmp(saved.name, "Darkroom") == 0);
  for(uint32_t i = 0; i < SC_CONFIG_PAIRING_BYTES; i++)
    CHECK(saved.pairing[i] == i);
  CHECK(sc_setup_has_network(&g_setup));
  CHECK(strcmp(sc_setup_saved_config(&g_setup)->networks[0].ssid, "Home") == 0);

  /* done again: the same answer, no second write */
  CHECK(answers("POST", "/setup/done", NULL, 200, done));
  CHECK(g_ram.programs == programs);
  CHECK(answers("GET", "/setup/status", NULL, 200, STATUS_CONNECTED("done")));
  CHECK(answers("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}", 409,
                "{\"error\":\"setup is done\"}"));

  /* the AP closes SC_SETUP_CLOSE_AFTER_MS after the first poll that
   * saw done, once */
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

static void test_done_failures(void) {
  /* no random numbers: nothing written, still connected */
  fresh();
  connect_home(0);
  g_script.is_random_failing = true;
  CHECK(answers("POST", "/setup/done", NULL, 500,
                "{\"error\":\"no random numbers\"}"));
  CHECK(is_flash_untouched());
  CHECK(ask("GET", "/setup/status", NULL) == 200);
  CHECK(starts_with(g_body, "{\"state\":\"connected\""));
  /* the flash fails: still connected, the retry works */
  g_script.is_random_failing = false;
  g_ram.programs_left = 0;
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

static void test_existing_config(void) {
  /* a unit set up before (the AP reopened later): the saved networks
   * stay behind the new one, the name stays when none is posted */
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
  g_script.join = SC_SETUP_JOIN_CONNECTED;
  g_script.ipv4[0] = 10;
  g_script.ipv4[3] = 9;
  sc_setup_poll(&g_setup, 0);
  CHECK(ask("POST", "/setup/done", NULL) == 200);
  CHECK(starts_with(g_body, "{\"url\":\"https://10.0.0.9/\","));
  sc_config after;
  CHECK(sc_config_load(&g_flash, &after) == SC_CONFIG_FOUND);
  CHECK(after.network_count == 3);
  CHECK(strcmp(after.networks[0].ssid, "Studio") == 0);
  CHECK(strcmp(after.networks[1].ssid, "Home") == 0);
  CHECK(strcmp(after.networks[2].ssid, "Old") == 0);
  CHECK(strcmp(after.name, "Lab") == 0);
}

static void test_licensed(void) {
  fresh();
  g_device.kind = SC_SETUP_LICENSED;
  g_device.fingerprint[0] = 0;
  CHECK(answers("GET", "/setup/status", NULL, 200,
                "{\"state\":\"idle\",\"reason\":null,\"ip\":null,"
                "\"device\":\"Sancho-1A2B\",\"kind\":\"licensed\","
                "\"url\":null,\"fingerprint\":null}"));
  CHECK(ask("POST", "/setup/join", "{\"ssid\":\"Home\",\"psk\":\"\"}") == 202);
  g_script.join = SC_SETUP_JOIN_CONNECTED;
  g_script.ipv4[0] = 192;
  g_script.ipv4[1] = 168;
  g_script.ipv4[2] = 1;
  g_script.ipv4[3] = 77;
  sc_setup_poll(&g_setup, 0);
  CHECK(answers("POST", "/setup/done", NULL, 200,
                "{\"url\":\"https://192.168.1.77/\",\"fingerprint\":null,"
                "\"pairing\":\"000102030405060708090a0b0c0d0e0f"
                "101112131415161718191a1b1c1d1e1f\"}"));
}

int main(void) {
  test_init();
  test_redirect();
  test_page();
  test_scan();
  test_join_refusals();
  test_join_decoding();
  test_join_outcomes();
  test_timeout();
  test_done();
  test_done_failures();
  test_existing_config();
  test_licensed();
  return TEST_DONE();
}
