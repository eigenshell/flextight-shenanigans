/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash_ram.h"
#include "ft_focus.h"
#include "ft_microcode.h"
#include "ft_sha256.h"
#include "sc_api_reply.h"
#include "sc_events.h"
#include "sc_microcode.h"
#include "sc_microcode_store.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "sc_record.h"
#include "sc_scanner.h"
#include "test/ftest.h"

#define LOG_TEXT_BYTES 4096
#define REPLY_TEXT_BYTES (SC_API_FIXED_MAX + 1)
#define EXPECTED_TEXT_BYTES 512
#define STORED_TEXT_BYTES 256
#define FIRST_IMAGE_SEED 0
#define SECOND_IMAGE_SEED 1
#define UNKNOWN_IMAGE_BYTE 0x01
#define KNOWN_IMAGES 2
#define FIRST_VERSION "synthetic (tests only)"
#define SECOND_VERSION "second synthetic (tests only)"
#define MODELS "the simulated scanner"
#define UNVERIFIED_PHRASE \
  "I UNDERSTAND THE RISK, CONTINUE UPLOADING UNVERIFIED SCANNER FIRMWARE"
#define NOTHING_STORED_STATE \
  "{\"scanner\":\"none\",\"stored\":null,\"state\":\"idle\",\"error\":null}"

typedef struct reply_seen {
  int code;
  char body[REPLY_TEXT_BYTES];
} reply_seen;

static char g_log[LOG_TEXT_BYTES];
static uint8_t g_first_image[FT_MICROCODE_BYTES];
static uint8_t g_second_image[FT_MICROCODE_BYTES];
static uint8_t g_unknown_image[FT_MICROCODE_BYTES];
static char g_first_sha256[FT_SHA256_HEX_BYTES];
static char g_second_sha256[FT_SHA256_HEX_BYTES];
static ft_microcode_entry g_known[KNOWN_IMAGES];
static flash_ram g_ram;
static sc_flash g_flash;
static sc_queue g_queue;
static sc_events g_events;
static sc_microcode_config g_config;
static sc_scanner_config g_scanner_config;

static void keep_log_line(void* context, const char* line_without_newline) {
  (void)context;
  size_t length = strlen(g_log);
  snprintf(g_log + length, sizeof g_log - length, "%s\n", line_without_newline);
}

static const sc_platform g_platform = {.log = keep_log_line};

static bool is_logged(const char* line) { return strstr(g_log, line) != NULL; }

static void fill_synthetic_image(uint8_t image[FT_MICROCODE_BYTES],
                                 uint32_t seed) {
  for(uint32_t index = 0; index < FT_MICROCODE_BYTES; index++) {
    image[index] = (uint8_t)(((index * 7u + 3u + seed) ^ (index >> 8)) & 0xFFu);
  }
}

static void write_sha256(const uint8_t image[FT_MICROCODE_BYTES],
                         char hex[FT_SHA256_HEX_BYTES]) {
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  ft_sha256(image, FT_MICROCODE_BYTES, digest);
  ft_sha256_hex(digest, hex);
}

static void make_the_images(void) {
  fill_synthetic_image(g_first_image, FIRST_IMAGE_SEED);
  fill_synthetic_image(g_second_image, SECOND_IMAGE_SEED);
  memset(g_unknown_image, UNKNOWN_IMAGE_BYTE, sizeof g_unknown_image);
  write_sha256(g_first_image, g_first_sha256);
  write_sha256(g_second_image, g_second_sha256);
  CHECK(strcmp(g_first_sha256,
               "3440e61717dec13601fb882c503bc3b9ecbed60732dfab"
               "dac2d4c24c5103bae4") == 0);
  g_known[0].file_sha256_lower_hex = g_first_sha256;
  g_known[0].version = FIRST_VERSION;
  g_known[0].models_tested_on = MODELS;
  g_known[1].file_sha256_lower_hex = g_second_sha256;
  g_known[1].version = SECOND_VERSION;
  g_known[1].models_tested_on = MODELS;
}

static void use_scanners(const char* devs) {
  CHECK(setenv("FTIO_FAKE_DEVS", devs, 1) == 0);
}

static void init_knowing(bool is_mapped, const ft_microcode_entry* known,
                         uint32_t known_count) {
  g_log[0] = '\0';
  memset(&g_config, 0, sizeof g_config);
  g_config.data = &g_flash;
  g_config.data_mapped_or_null = is_mapped ? g_ram.bytes : NULL;
  g_config.known = known;
  g_config.known_count = known_count;
  g_config.queue = &g_queue;
  g_config.events = &g_events;
  g_config.platform = &g_platform;
  sc_microcode_init(&g_config);
  memset(&g_scanner_config, 0, sizeof g_scanner_config);
  g_scanner_config.image = sc_microcode_image();
  g_scanner_config.watcher = sc_microcode_watcher();
  sc_scanner_init(&g_scanner_config);
}

static void init_keeping_the_flash(bool is_mapped) {
  init_knowing(is_mapped, g_known, KNOWN_IMAGES);
}

static void start(const char* devs, bool is_mapped) {
  sc_scanner_close();
  use_scanners(devs);
  flash_ram_init(&g_ram, &g_flash);
  sc_events_init(&g_events, 1);
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.first_hold_ms = SC_SCANNER_WARM_LAMP_FIRST_HOLD_MS;
  config.scanner = sc_scanner_for_queue();
  sc_queue_init(&g_queue, &config);
  init_keeping_the_flash(is_mapped);
}

static void finish(void) {
  sc_queue_destroy(&g_queue);
  sc_scanner_close();
}

static reply_seen copy_reply(const sc_api_reply* reply) {
  reply_seen seen;
  memset(&seen, 0, sizeof seen);
  seen.code = reply->head.code;
  CHECK(reply->body == SC_API_BODY_FIXED);
  CHECK(reply->fixed_length < sizeof seen.body);
  memcpy(seen.body, reply->fixed, reply->fixed_length);
  return seen;
}

static reply_seen get(void) {
  static sc_api_reply reply;
  memset(&reply, 0, sizeof reply);
  sc_microcode_get(&reply);
  return copy_reply(&reply);
}

static reply_seen post_saying(const uint8_t* image, size_t length_bytes,
                              bool has_job, const char* phrase) {
  static sc_api_reply reply;
  memset(&reply, 0, sizeof reply);
  sc_microcode_post(&reply, (const char*)image, length_bytes, has_job, phrase);
  return copy_reply(&reply);
}

static reply_seen post(const uint8_t* image, size_t length_bytes,
                       bool has_job) {
  return post_saying(image, length_bytes, has_job, "");
}

static void write_stored_json(char* out, size_t capacity, const char* sha256,
                              const char* version) {
  snprintf(out, capacity,
           "{\"sha256\":\"%s\",\"version\":\"%s\",\"models\":\"%s\"}", sha256,
           version, MODELS);
}

static void write_posted_json(char* out, size_t capacity, const char* sha256,
                              const char* version, bool is_uploading) {
  char stored[STORED_TEXT_BYTES];
  write_stored_json(stored, sizeof stored, sha256, version);
  snprintf(out, capacity, "{\"stored\":%s,\"uploading\":%s}", stored,
           is_uploading ? "true" : "false");
}

static void write_state_json(char* out, size_t capacity, const char* scanner,
                             const char* sha256_or_null, const char* state,
                             const char* error_json) {
  char stored[STORED_TEXT_BYTES] = "null";
  if(sha256_or_null != NULL) {
    write_stored_json(stored, sizeof stored, sha256_or_null, FIRST_VERSION);
  }
  snprintf(out, capacity,
           "{\"scanner\":\"%s\",\"stored\":%s,\"state\":\"%s\","
           "\"error\":%s}",
           scanner, stored, state, error_json);
}

static void note_seen(sc_scanner_seen seen) {
  sc_scanner_watcher watcher = sc_microcode_watcher();
  watcher.note_seen(watcher.context, seen);
}

static void note_upload(sc_scanner_upload upload, const char* error_or_null) {
  sc_scanner_watcher watcher = sc_microcode_watcher();
  watcher.note_upload(watcher.context, upload, error_or_null);
}

static void test_get_with_nothing_stored(void) {
  start("none", false);
  reply_seen state = get();
  CHECK(state.code == 200);
  CHECK(strcmp(state.body, NOTHING_STORED_STATE) == 0);
  CHECK(is_logged("no microcode stored\n"));
  finish();
}

static void test_post_wrong_size_400(void) {
  start("none", false);
  reply_seen posted = post(g_first_image, FT_MICROCODE_BYTES - 1, false);
  CHECK(posted.code == 400);
  CHECK(strcmp(posted.body, "{\"error\":\"size\",\"size\":65535}") == 0);
  posted = post(g_first_image, 0, false);
  CHECK(posted.code == 400);
  CHECK(strcmp(posted.body, "{\"error\":\"size\",\"size\":0}") == 0);
  CHECK(strcmp(get().body, NOTHING_STORED_STATE) == 0);
  finish();
}

static void test_post_unknown_422(void) {
  start("none", false);
  reply_seen posted = post(g_unknown_image, FT_MICROCODE_BYTES, false);
  char unknown_sha256[FT_SHA256_HEX_BYTES];
  write_sha256(g_unknown_image, unknown_sha256);
  char expected[EXPECTED_TEXT_BYTES];
  snprintf(expected, sizeof expected,
           "{\"error\":\"unknown\",\"sha256\":\"%s\",\"phrase\":\"%s\"}",
           unknown_sha256, UNVERIFIED_PHRASE);
  CHECK(posted.code == 422);
  CHECK(strstr(posted.body, "\"error\":\"unknown\"") != NULL);
  CHECK(strcmp(posted.body, expected) == 0);
  CHECK(strcmp(get().body, NOTHING_STORED_STATE) == 0);
  finish();
}

static void test_post_unknown_with_a_wrong_phrase_is_still_422(void) {
  static const char* WRONG[] = {
    "", "i understand the risk, continue uploading unverified scanner firmware",
    UNVERIFIED_PHRASE " ", "I UNDERSTAND THE RISK"};
  start("none", false);
  for(size_t i = 0; i < sizeof WRONG / sizeof WRONG[0]; i++) {
    reply_seen posted =
      post_saying(g_unknown_image, FT_MICROCODE_BYTES, false, WRONG[i]);
    CHECK(posted.code == 422);
    CHECK(strstr(posted.body, "\"error\":\"unknown\"") != NULL);
  }
  CHECK(strcmp(get().body, NOTHING_STORED_STATE) == 0);
  finish();
}

static void test_post_while_a_task_is_queued_409(void) {
  start("none", false);
  reply_seen posted = post(g_first_image, FT_MICROCODE_BYTES, true);
  CHECK(posted.code == 409);
  CHECK(strcmp(posted.body,
               "{\"error\":\"busy: a task is queued or running\"}") == 0);
  CHECK(strcmp(get().body, NOTHING_STORED_STATE) == 0);
  CHECK(sc_queue_step(&g_queue) != SC_STEP_QUEUED_CALL);
  finish();
}

static void test_post_while_an_upload_runs_409(void) {
  start("none", false);
  note_upload(SC_SCANNER_UPLOAD_RUNNING, NULL);
  reply_seen posted = post(g_first_image, FT_MICROCODE_BYTES, false);
  CHECK(posted.code == 409);
  CHECK(strcmp(posted.body,
               "{\"error\":\"busy: the microcode is being uploaded\"}") == 0);
  finish();
}

static void test_post_with_the_scanner_running_stores_without_upload(void) {
  start("micro-scan", false);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  uint64_t events_before_the_post = sc_events_top(&g_events);
  reply_seen posted = post(g_first_image, FT_MICROCODE_BYTES, false);
  char expected[EXPECTED_TEXT_BYTES];
  write_posted_json(expected, sizeof expected, g_first_sha256, FIRST_VERSION,
                    false);
  CHECK(posted.code == 202);
  CHECK(strstr(posted.body, "\"uploading\":false") != NULL);
  CHECK(strcmp(posted.body, expected) == 0);
  CHECK(sc_events_top(&g_events) != events_before_the_post);
  CHECK(is_logged("microcode stored, " FIRST_VERSION "\n"));
  reply_seen state = get();
  write_state_json(expected, sizeof expected, "microcode", g_first_sha256,
                   "idle", "null");
  CHECK(state.code == 200);
  CHECK(strcmp(state.body, expected) == 0);
  CHECK(sc_queue_step(&g_queue) != SC_STEP_QUEUED_CALL);
  finish();
}

static void test_post_with_a_loader_posts_the_bring_up_and_ends_with_an_event(
  void) {
  start("loader-up", false);
  note_seen(SC_SCANNER_SEEN_LOADER);
  reply_seen posted = post(g_first_image, FT_MICROCODE_BYTES, false);
  char expected[EXPECTED_TEXT_BYTES];
  write_posted_json(expected, sizeof expected, g_first_sha256, FIRST_VERSION,
                    true);
  CHECK(posted.code == 202);
  CHECK(strstr(posted.body, "\"uploading\":true") != NULL);
  CHECK(strcmp(posted.body, expected) == 0);
  CHECK(strstr(get().body, "\"state\":\"uploading\"") != NULL);
  uint64_t events_before_the_call = sc_events_top(&g_events);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_QUEUED_CALL);
  reply_seen state = get();
  bool is_ended = strstr(state.body, "\"state\":\"idle\"") != NULL ||
                  strstr(state.body, "\"state\":\"failed\"") != NULL;
  CHECK(is_ended);
  write_state_json(expected, sizeof expected, "microcode", g_first_sha256,
                   "idle", "null");
  CHECK(strcmp(state.body, expected) == 0);
  CHECK(sc_events_top(&g_events) != events_before_the_call);
  finish();
}

static void test_a_bring_up_that_finds_no_scanner_ends_with_an_event(void) {
  start("none", false);
  reply_seen posted = post(g_first_image, FT_MICROCODE_BYTES, false);
  CHECK(posted.code == 202);
  CHECK(strstr(posted.body, "\"uploading\":true") != NULL);
  uint64_t events_before_the_call = sc_events_top(&g_events);
  CHECK(sc_queue_step(&g_queue) == SC_STEP_QUEUED_CALL);
  char expected[EXPECTED_TEXT_BYTES];
  write_state_json(expected, sizeof expected, "none", g_first_sha256, "failed",
                   "\"no scanner answered\"");
  CHECK(strcmp(get().body, expected) == 0);
  CHECK(sc_events_top(&g_events) != events_before_the_call);
  finish();
}

static void test_a_post_whose_store_fails_is_500_and_frees_the_next_post(void) {
  start("micro-scan", false);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  g_ram.programs_before_cut_or_no_cut = 0;
  reply_seen posted = post(g_first_image, FT_MICROCODE_BYTES, false);
  CHECK(posted.code == 500);
  CHECK(strcmp(posted.body, "{\"error\":\"cannot store the microcode\"}") == 0);
  CHECK(is_logged("cannot store the microcode\n"));
  CHECK(strstr(get().body, "\"stored\":null") != NULL);
  flash_ram_reboot(&g_ram);
  CHECK(post(g_first_image, FT_MICROCODE_BYTES, false).code == 202);
  finish();
}

static void test_what_the_scanner_notes_is_what_the_page_reads(void) {
  start("none", false);
  uint64_t events_before_the_notes = sc_events_top(&g_events);
  note_seen(SC_SCANNER_SEEN_LOADER);
  CHECK(sc_events_top(&g_events) != events_before_the_notes);
  note_upload(SC_SCANNER_UPLOAD_FAILED, "no scanner answered");
  char expected[EXPECTED_TEXT_BYTES];
  write_state_json(expected, sizeof expected, "loader", NULL, "failed",
                   "\"no scanner answered\"");
  CHECK(strcmp(get().body, expected) == 0);
  uint64_t events_before_the_same_note = sc_events_top(&g_events);
  note_seen(SC_SCANNER_SEEN_LOADER);
  CHECK(sc_events_top(&g_events) == events_before_the_same_note);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  note_upload(SC_SCANNER_UPLOAD_IDLE, NULL);
  write_state_json(expected, sizeof expected, "microcode", NULL, "idle",
                   "null");
  CHECK(strcmp(get().body, expected) == 0);
  finish();
}

static const uint8_t* borrow(char reason[SC_SCANNER_REASON_BYTES]) {
  sc_scanner_image image = sc_microcode_image();
  reason[0] = '\0';
  return image.borrow_or_null(image.context, reason);
}

static void give_back(const uint8_t* lent) {
  sc_scanner_image image = sc_microcode_image();
  image.give_back(image.context, lent);
}

static bool is_inside_the_mapped_flash(const uint8_t* lent) {
  return lent >= g_ram.bytes && lent < g_ram.bytes + sizeof g_ram.bytes;
}

static void check_borrow_returns_the_stored_bytes(bool is_mapped) {
  start("micro-scan", is_mapped);
  char reason[SC_SCANNER_REASON_BYTES];
  CHECK(borrow(reason) == NULL);
  CHECK(reason[0] == '\0');
  note_seen(SC_SCANNER_SEEN_RUNNING);
  CHECK(post(g_first_image, FT_MICROCODE_BYTES, false).code == 202);
  const uint8_t* lent = borrow(reason);
  CHECK(lent != NULL);
  CHECK(memcmp(lent, g_first_image, FT_MICROCODE_BYTES) == 0);
  CHECK(is_inside_the_mapped_flash(lent) == is_mapped);
  give_back(lent);
  finish();
}

static void test_image_borrow_returns_the_stored_bytes(void) {
  check_borrow_returns_the_stored_bytes(false);
  check_borrow_returns_the_stored_bytes(true);
}

static void test_a_mapped_image_whose_bytes_changed_is_not_lent(void) {
  start("micro-scan", true);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  CHECK(post(g_first_image, FT_MICROCODE_BYTES, false).code == 202);
  char reason[SC_SCANNER_REASON_BYTES];
  const uint8_t* lent = borrow(reason);
  CHECK(lent != NULL && is_inside_the_mapped_flash(lent));
  give_back(lent);
  size_t at = (size_t)(lent - g_ram.bytes);
  g_ram.bytes[at + FT_MICROCODE_BYTES / 2] ^= 0x01;
  CHECK(borrow(reason) == NULL);
  finish();
}

static void check_an_image_no_longer_known_is_neither_found_nor_lent(
  bool is_mapped) {
  start("micro-scan", is_mapped);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  CHECK(post(g_first_image, FT_MICROCODE_BYTES, false).code == 202);
  init_knowing(is_mapped, &g_known[1], 1);
  CHECK(is_logged("no microcode stored\n"));
  CHECK(strcmp(get().body, NOTHING_STORED_STATE) == 0);
  char reason[SC_SCANNER_REASON_BYTES];
  CHECK(borrow(reason) == NULL);
  CHECK(reason[0] == '\0');
  finish();
}

static void test_an_image_no_longer_known_is_neither_found_nor_lent(void) {
  check_an_image_no_longer_known_is_neither_found_nor_lent(false);
  check_an_image_no_longer_known_is_neither_found_nor_lent(true);
}

static void check_init_finds_the_stored_image(bool is_mapped) {
  start("micro-scan", is_mapped);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  CHECK(post(g_first_image, FT_MICROCODE_BYTES, false).code == 202);
  init_keeping_the_flash(is_mapped);
  CHECK(is_logged("microcode stored: " FIRST_VERSION "\n"));
  char expected[EXPECTED_TEXT_BYTES];
  write_state_json(expected, sizeof expected, "none", g_first_sha256, "idle",
                   "null");
  CHECK(strcmp(get().body, expected) == 0);
  finish();
}

static void write_unverified_stored_json(char* out, size_t capacity,
                                         const char* sha256) {
  snprintf(out, capacity,
           "{\"sha256\":\"%s\",\"version\":\"unverified\",\"models\":\"\","
           "\"verified\":false}",
           sha256);
}

static void check_an_unknown_image_with_the_phrase_is_kept_unverified(
  bool is_mapped) {
  char unknown_sha256[FT_SHA256_HEX_BYTES];
  write_sha256(g_unknown_image, unknown_sha256);
  char stored[STORED_TEXT_BYTES];
  write_unverified_stored_json(stored, sizeof stored, unknown_sha256);
  char expected[EXPECTED_TEXT_BYTES];
  char line[EXPECTED_TEXT_BYTES];
  start("micro-scan", is_mapped);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  reply_seen posted =
    post_saying(g_unknown_image, FT_MICROCODE_BYTES, false, UNVERIFIED_PHRASE);
  CHECK(posted.code == 202);
  snprintf(expected, sizeof expected, "{\"stored\":%s,\"uploading\":false}",
           stored);
  CHECK(strcmp(posted.body, expected) == 0);
  snprintf(line, sizeof line,
           "microcode stored, unverified (sha256 %s): the user accepted the "
           "risk\n",
           unknown_sha256);
  CHECK(is_logged(line));
  init_keeping_the_flash(is_mapped);
  snprintf(line, sizeof line, "microcode stored: unverified (sha256 %s)\n",
           unknown_sha256);
  CHECK(is_logged(line));
  snprintf(expected, sizeof expected,
           "{\"scanner\":\"none\",\"stored\":%s,\"state\":\"idle\","
           "\"error\":null}",
           stored);
  CHECK(strcmp(get().body, expected) == 0);
  char reason[SC_SCANNER_REASON_BYTES];
  const uint8_t* lent = borrow(reason);
  CHECK(lent != NULL);
  if(lent == NULL) return;
  CHECK(memcmp(lent, g_unknown_image, FT_MICROCODE_BYTES) == 0);
  snprintf(line, sizeof line, "uploading unverified microcode, sha256 %s\n",
           unknown_sha256);
  CHECK(is_logged(line));
  give_back(lent);
  if(is_mapped) {
    size_t at = (size_t)(lent - g_ram.bytes);
    g_ram.bytes[at + FT_MICROCODE_BYTES / 3] ^= 0x01;
    CHECK(borrow(reason) == NULL);
  }
  finish();
}

static void test_an_unknown_image_with_the_phrase_is_kept_unverified(void) {
  check_an_unknown_image_with_the_phrase_is_kept_unverified(false);
  check_an_unknown_image_with_the_phrase_is_kept_unverified(true);
}

static void check_an_acceptance_for_another_image_is_no_acceptance(
  bool is_mapped) {
  char second_mark[SC_MICROCODE_UNVERIFIED_MARK_BYTES + 1];
  snprintf(second_mark, sizeof second_mark, "%s%s",
           SC_MICROCODE_UNVERIFIED_MARK_START, g_second_sha256);
  start("micro-scan", is_mapped);
  sc_record record = {&g_flash, SC_MICROCODE_STORE_OFFSET,
                      SC_MICROCODE_STORE_COPY_BYTES};
  CHECK(sc_record_write_in_two(&record, g_unknown_image, FT_MICROCODE_BYTES,
                               (const uint8_t*)second_mark,
                               SC_MICROCODE_UNVERIFIED_MARK_BYTES) == 0);
  init_keeping_the_flash(is_mapped);
  CHECK(is_logged("no microcode stored\n"));
  char reason[SC_SCANNER_REASON_BYTES];
  CHECK(borrow(reason) == NULL);
  finish();
}

static void test_an_acceptance_for_another_image_is_no_acceptance(void) {
  check_an_acceptance_for_another_image_is_no_acceptance(false);
  check_an_acceptance_for_another_image_is_no_acceptance(true);
}

static void test_the_phrase_changes_nothing_for_a_known_image(void) {
  start("micro-scan", false);
  note_seen(SC_SCANNER_SEEN_RUNNING);
  reply_seen posted =
    post_saying(g_first_image, FT_MICROCODE_BYTES, false, UNVERIFIED_PHRASE);
  char expected[EXPECTED_TEXT_BYTES];
  write_posted_json(expected, sizeof expected, g_first_sha256, FIRST_VERSION,
                    false);
  CHECK(posted.code == 202);
  CHECK(strcmp(posted.body, expected) == 0);
  finish();
}

static void test_init_finds_the_stored_image(void) {
  check_init_finds_the_stored_image(false);
  check_init_finds_the_stored_image(true);
}

static void test_import_only_when_none_stored(void) {
  start("micro-scan", false);
  g_log[0] = '\0';
  char reason[SC_MICROCODE_REASON_BYTES];
  char unknown_sha256[FT_SHA256_HEX_BYTES];
  write_sha256(g_unknown_image, unknown_sha256);
  char expected[EXPECTED_TEXT_BYTES];
  snprintf(expected, sizeof expected, "sha256 %s is not on the known list",
           unknown_sha256);
  CHECK(sc_microcode_is_stored() == false);
  CHECK(sc_microcode_import_if_none_stored(g_unknown_image, FT_MICROCODE_BYTES,
                                           reason) != 0);
  CHECK(strcmp(reason, expected) == 0);
  CHECK(sc_microcode_import_if_none_stored(
          g_first_image, FT_MICROCODE_BYTES - 1, reason) != 0);
  CHECK(strcmp(reason, "not 65536 bytes") == 0);
  CHECK(strcmp(get().body, NOTHING_STORED_STATE) == 0);
  CHECK(sc_microcode_is_stored() == false);
  uint64_t events_before_the_import = sc_events_top(&g_events);
  CHECK(sc_microcode_import_if_none_stored(g_first_image, FT_MICROCODE_BYTES,
                                           reason) == 0);
  CHECK(sc_events_top(&g_events) != events_before_the_import);
  CHECK(sc_microcode_is_stored());
  CHECK(sc_microcode_import_if_none_stored(g_second_image, FT_MICROCODE_BYTES,
                                           reason) != 0);
  CHECK(strcmp(reason, "a microcode is stored already") == 0);
  write_state_json(expected, sizeof expected, "none", g_first_sha256, "idle",
                   "null");
  CHECK(strcmp(get().body, expected) == 0);
  CHECK(g_log[0] == '\0');
  init_keeping_the_flash(false);
  CHECK(strcmp(get().body, expected) == 0);
  CHECK(sc_microcode_is_stored());
  CHECK(sc_queue_step(&g_queue) != SC_STEP_QUEUED_CALL);
  finish();
}

static void test_an_import_whose_store_fails_says_so(void) {
  start("micro-scan", false);
  g_ram.programs_before_cut_or_no_cut = 0;
  char reason[SC_MICROCODE_REASON_BYTES];
  CHECK(sc_microcode_import_if_none_stored(g_first_image, FT_MICROCODE_BYTES,
                                           reason) != 0);
  CHECK(strcmp(reason, "cannot store the microcode") == 0);
  CHECK(sc_microcode_is_stored() == false);
  flash_ram_reboot(&g_ram);
  CHECK(sc_microcode_import_if_none_stored(g_first_image, FT_MICROCODE_BYTES,
                                           reason) == 0);
  finish();
}

int main(void) {
  make_the_images();
  test_get_with_nothing_stored();
  test_post_wrong_size_400();
  test_post_unknown_422();
  test_post_unknown_with_a_wrong_phrase_is_still_422();
  test_an_unknown_image_with_the_phrase_is_kept_unverified();
  test_the_phrase_changes_nothing_for_a_known_image();
  test_an_acceptance_for_another_image_is_no_acceptance();
  test_post_while_a_task_is_queued_409();
  test_post_while_an_upload_runs_409();
  test_post_with_the_scanner_running_stores_without_upload();
  test_a_bring_up_that_finds_no_scanner_ends_with_an_event();
  test_a_post_whose_store_fails_is_500_and_frees_the_next_post();
  test_what_the_scanner_notes_is_what_the_page_reads();
  test_image_borrow_returns_the_stored_bytes();
  test_a_mapped_image_whose_bytes_changed_is_not_lent();
  test_an_image_no_longer_known_is_neither_found_nor_lent();
  test_init_finds_the_stored_image();
  test_import_only_when_none_stored();
  test_an_import_whose_store_fails_says_so();
  test_post_with_a_loader_posts_the_bring_up_and_ends_with_an_event();
  return TEST_DONE();
}
