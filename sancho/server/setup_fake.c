/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "setup_fake.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

#include "control.h"
#include "flash_file.h"
#include "http.h"
#include "sc_config.h"
#include "sc_setup.h"

/* the Pico's data partition (plan S2): 256 KiB of 4 KiB sectors and
 * 256-byte pages, as the RP2350's flash */
#define DATA_PARTITION_BYTES (256 * 1024)
#define SECTOR_BYTES 4096
#define PAGE_BYTES 256
/* how long the scripted radio's scan and join take */
#define SCAN_MS 1000
#define JOIN_MS 1500
/* the scripted networks a scan shows while it still runs */
#define EARLY_NETWORKS 3

/* What the scripted radio finds, raw: "Home" twice, a hidden one, UTF-8
 * in a name; "Faraway" fails to join (no_network). */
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
  {"Faraway", -89, SC_SETUP_AUTH_WPA2},
};

/* The scripted radio's state. */
typedef struct fake_radio {
  /* a scan was started; when */
  bool has_scanned;
  uint32_t scan_started_ms;
  /* a join was started; when, and how it will end */
  bool has_joined;
  uint32_t join_started_ms;
  sc_setup_join outcome;
  sc_setup_reason reason;
} fake_radio;

static fake_radio g_radio_state;
static flash_file g_flash_file;
static sc_flash g_flash;
static sc_setup g_setup;
/* every sc_setup call holds it: ftwebd serves each request on its own
 * thread, sc_setup is for one */
static pthread_mutex_t g_setup_lock = PTHREAD_MUTEX_INITIALIZER;

static int32_t fake_scan_start(void* ctx) {
  fake_radio* radio = ctx;
  radio->has_scanned = true;
  radio->scan_started_ms = control_now_ms();
  return 0;
}

static int32_t fake_scan_results(void* ctx, sc_setup_network* out,
                                 uint32_t capacity, bool* is_busy) {
  fake_radio* radio = ctx;
  *is_busy = false;
  if(radio->has_scanned == false) return 0;
  uint32_t count = sizeof scripted / sizeof scripted[0];
  if(control_now_ms() - radio->scan_started_ms < SCAN_MS) {
    *is_busy = true;
    count = EARLY_NETWORKS;
  }
  if(count > capacity) count = capacity;
  for(uint32_t i = 0; i < count; i++) {
    memset(&out[i], 0, sizeof out[i]);
    snprintf(out[i].ssid, sizeof out[i].ssid, "%s", scripted[i].ssid);
    out[i].rssi = scripted[i].rssi;
    out[i].auth = scripted[i].auth;
  }
  /* safe: count is at most the script's length */
  return (int32_t)count;
}

static int32_t fake_join_start(void* ctx, const char* ssid, const char* psk) {
  fake_radio* radio = ctx;
  radio->has_joined = true;
  radio->join_started_ms = control_now_ms();
  radio->outcome = SC_SETUP_JOIN_CONNECTED;
  radio->reason = SC_SETUP_REASON_NONE;
  if(strcmp(ssid, "Faraway") == 0) {
    radio->outcome = SC_SETUP_JOIN_FAILED;
    radio->reason = SC_SETUP_REASON_NO_NETWORK;
  }
  if(strncmp(psk, "wrong", 5) == 0) {
    radio->outcome = SC_SETUP_JOIN_FAILED;
    radio->reason = SC_SETUP_REASON_PASSWORD;
  }
  printf("ftwebd_fake: setup joins \"%s\"\n", ssid);
  return 0;
}

static sc_setup_join fake_join_poll(void* ctx, sc_setup_reason* reason,
                                    uint8_t ipv4[4]) {
  fake_radio* radio = ctx;
  if(radio->has_joined == false) return SC_SETUP_JOIN_BUSY;
  if(control_now_ms() - radio->join_started_ms < JOIN_MS)
    return SC_SETUP_JOIN_BUSY;
  *reason = radio->reason;
  ipv4[0] = 192;
  ipv4[1] = 168;
  ipv4[2] = 1;
  ipv4[3] = 77;
  return radio->outcome;
}

static void fake_ap_close(void* ctx) {
  (void)ctx;
  printf("ftwebd_fake: setup AP closed (the Pico stops its AP here)\n");
  fflush(stdout);
}

static int32_t fake_fill_random(void* ctx, uint8_t* out, uint32_t length) {
  (void)ctx;
  uint32_t done = 0;
  while(done < length) {
    ssize_t got = getrandom(out + done, length - done, 0);
    if(got <= 0) return -1;
    /* safe: got is positive and at most length - done */
    done += (uint32_t)got;
  }
  return 0;
}

static const sc_setup_radio g_radio = {
  fake_scan_start, fake_scan_results, fake_join_start, fake_join_poll,
  fake_ap_close,   fake_fill_random,  &g_radio_state,
};

/* a self-flashed unit; the fingerprint is made up (the fake speaks
 * plain http, no certificate stands behind it) */
static const sc_setup_device g_device = {
  "C0DE",
  "Sancho-C0DE",
  SC_SETUP_SELF_FLASHED,
  "5ac0de005ac0de005ac0de005ac0de005ac0de005ac0de005ac0de005ac0de00",
};

int32_t setup_fake_init(const char* flash_path) {
  if(flash_file_open(&g_flash_file, flash_path, DATA_PARTITION_BYTES,
                     SECTOR_BYTES, PAGE_BYTES, &g_flash) != 0)
    return -1;
  if(sc_setup_init(&g_setup, &g_flash, &g_radio, &g_device) != 0) {
    flash_file_close(&g_flash_file);
    return -1;
  }
  const sc_config* saved = sc_setup_saved_config(&g_setup);
  if(saved != NULL)
    printf("ftwebd_fake: setup record has %" PRIu32 " networks\n",
           saved->network_count);
  return 0;
}

/* true when path is one of the portal's own (/setup/microcode is the
 * main page's, plan S4) */
static bool is_portal_path(const char* path) {
  static const char* paths[] = {"/setup", "/setup/scan", "/setup/join",
                                "/setup/status", "/setup/done"};
  for(uint32_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
    if(strcmp(path, paths[i]) == 0) return true;
  }
  return false;
}

/* sc_setup's answer as the reply: its body (sc_setup's buffer, valid
 * only until the next request) and Location copied to the heap, freed
 * when sent; no-store, and the connection closes, as sc_setup asks */
static void put_reply(const sc_setup_reply* answer, sc_api_reply* reply) {
  size_t location_length =
    answer->location != NULL ? strlen(answer->location) + 1 : 0;
  char* bytes = malloc((size_t)answer->body_length + location_length + 1);
  if(bytes == NULL) {
    sc_api_reply_error(reply, 500, "out of memory");
    reply->head.is_keep_alive = false;
    return;
  }
  memcpy(bytes, answer->body, answer->body_length);
  char* location = bytes + answer->body_length;
  if(answer->location != NULL)
    memcpy(location, answer->location, location_length);
  sc_api_reply_memory(reply, answer->status, answer->content_type, "no-store",
                      bytes, answer->body_length, free);
  reply->head.encoding = answer->content_encoding;
  reply->head.location = answer->location != NULL ? location : NULL;
  reply->head.is_keep_alive = false;
}

bool setup_fake_route(http_req* r, sc_api_reply* reply) {
  if(is_portal_path(r->path) == false) return false;
  pthread_mutex_lock(&g_setup_lock);
  sc_setup_poll(&g_setup, control_now_ms());
  sc_setup_reply answer;
  /* the fake answers on whatever address it listens on, so it hands
   * sc_setup the AP's own: no request is a captive probe here (the
   * redirect is sancho/setup/test/test_setup's) */
  /* safe: http_read keeps bodies far below 4 GiB (HTTP_UPLOAD_BODY_MAX) */
  sc_setup_handle(&g_setup, r->method, SC_SETUP_AP_ADDRESS, r->path, r->body,
                  (uint32_t)r->nbody, &answer);
  /* copied with the lock held: answer's body is sc_setup's buffer */
  put_reply(&answer, reply);
  pthread_mutex_unlock(&g_setup_lock);
  return true;
}
