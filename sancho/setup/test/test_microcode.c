/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_microcode.h"
#include "sc_microcode.h"
#include "sc_microcode_page.h"
#include "sc_microcode_store.h"
#include "test/flash_ram.h"
#include "test/ftest.h"

#define SHA256_A \
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4"
#define SHA256_B \
  "2f9b6840ed07a3e02f033ef7abf059c90f097be7dd1882be9facf66d17de7a08"
#define SHA256_A_FLIPPED \
  "fd11e8b03a709df1521a0e5572aba5704e903849f715d84d87e9ce7caeed3064"

#define RECORD_MAGIC "SCRD"
#define RECORD_HEADER_BYTES 20
#define GZIP_MAGIC_FIRST 0x1f
#define GZIP_MAGIC_SECOND 0x8b
#define CUT_AT_THE_ERASE (-1)
#define CUT_AT_LAST_PAGE_AFTER_THE_IMAGE_LANDED 256

static const ft_microcode_entry TEST_LIST[] = {
  {SHA256_A, "synthetic A (tests only)", "the RAM flash"},
  {SHA256_B, "synthetic B (tests only)", "the RAM flash"},
};
static const uint32_t TEST_COUNT = sizeof TEST_LIST / sizeof TEST_LIST[0];
static const ft_microcode_entry LIST_WITHOUT_A[] = {
  {SHA256_B, "synthetic B (tests only)", "the RAM flash"},
};

static flash_ram ram;
static sc_flash flash;
static uint8_t image_a[FT_MICROCODE_BYTES];
static uint8_t image_b[FT_MICROCODE_BYTES];
static uint8_t scratch[FT_MICROCODE_BYTES];
static sc_microcode state;
static uint8_t reply_json[SC_MICROCODE_JSON_REPLY_MAX];
static uint32_t g_cadence_start_ms;
static uint32_t g_cadence_now_ms;

static void make_images(void) {
  for(uint32_t i = 0; i < FT_MICROCODE_BYTES; i++) {
    image_a[i] = (uint8_t)(((i * 7 + 3) ^ (i >> 8)) & 0xff);
    image_b[i] = (uint8_t)(((i * 13 + 5) ^ (i >> 7)) & 0xff);
  }
}

static bool is_flash_erased_from_to(uint32_t start, uint32_t end) {
  for(uint32_t i = start; i < end; i++) {
    if(ram.bytes[i] != 0xFF) return false;
  }
  return true;
}

static const char* body_text(const sc_setup_reply* reply) {
  static char text[2048];
  CHECK(reply->body_length < sizeof text);
  memcpy(text, reply->body, reply->body_length);
  text[reply->body_length] = 0;
  return text;
}

static void check_reply(const sc_setup_reply* reply, uint16_t status,
                        const char* body) {
  if(reply->status != status || strcmp(body_text(reply), body) != 0) {
    fprintf(stderr, "got %u %s\nwant %u %s\n", (unsigned)reply->status,
            body_text(reply), (unsigned)status, body);
  }
  CHECK(reply->status == status);
  CHECK(strcmp(body_text(reply), body) == 0);
}

static sc_setup_reply ask(const char* method, const char* path,
                          const uint8_t* body, uint32_t length) {
  sc_setup_reply reply;
  memset(&reply, 0xA5, sizeof reply);
  sc_microcode_handle(&state, method, path, body, length, reply_json, &reply);
  return reply;
}

static void test_round_trip(void) {
  flash_ram_init(&ram, &flash);
  ft_microcode_match match;
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_NONE);
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  CHECK(match.entry == &TEST_LIST[0]);
  memset(scratch, 0, sizeof scratch);
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_LOADED);
  CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
  CHECK(match.entry == &TEST_LIST[0]);
  CHECK(strcmp(match.sha256, SHA256_A) == 0);
  CHECK(ram.has_overprogram == false);
}

static void test_copy_a_is_magic_then_image_and_nothing_else_touched(void) {
  CHECK(memcmp(ram.bytes + SC_MICROCODE_STORE_OFFSET, RECORD_MAGIC, 4) == 0);
  CHECK(memcmp(ram.bytes + SC_MICROCODE_STORE_OFFSET + RECORD_HEADER_BYTES,
               image_a, FT_MICROCODE_BYTES) == 0);
  CHECK(is_flash_erased_from_to(0, SC_MICROCODE_STORE_OFFSET));
  uint32_t section_end =
    SC_MICROCODE_STORE_OFFSET + 2 * SC_MICROCODE_STORE_COPY_BYTES;
  CHECK(section_end == 0x32000u);
  CHECK(is_flash_erased_from_to(section_end, FLASH_RAM_BYTES));
}

static void test_second_image_goes_to_copy_b_and_copy_a_stays(void) {
  ft_microcode_match match;
  CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  CHECK(memcmp(ram.bytes +
                 SC_MICROCODE_STORE_OFFSET +
                 SC_MICROCODE_STORE_COPY_BYTES +
                 RECORD_HEADER_BYTES,
               image_b, FT_MICROCODE_BYTES) == 0);
  CHECK(memcmp(ram.bytes + SC_MICROCODE_STORE_OFFSET + RECORD_HEADER_BYTES,
               image_a, FT_MICROCODE_BYTES) == 0);
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_LOADED);
  CHECK(memcmp(scratch, image_b, FT_MICROCODE_BYTES) == 0);
  CHECK(match.entry == &TEST_LIST[1]);

  CHECK(sc_microcode_store_wipe(&flash) == 0);
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_NONE);
}

static void test_refusals_write_nothing(void) {
  flash_ram_init(&ram, &flash);
  ft_microcode_match match;
  CHECK(sc_microcode_store_save(&flash, image_a, 100, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_SAVE_REFUSED);
  CHECK(match.result == FT_MICROCODE_WRONG_SIZE);
  memcpy(scratch, image_a, FT_MICROCODE_BYTES);
  scratch[1000] ^= 1;
  CHECK(sc_microcode_store_save(&flash, scratch, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT,
                                &match) == SC_MICROCODE_SAVE_REFUSED);
  CHECK(match.result == FT_MICROCODE_UNKNOWN);
  CHECK(strcmp(match.sha256, SHA256_A_FLIPPED) == 0);
  const ft_microcode_entry* libft_list_with_no_synthetic_image =
    ft_microcode_tested;
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES,
                                libft_list_with_no_synthetic_image,
                                ft_microcode_tested_count,
                                &match) == SC_MICROCODE_SAVE_REFUSED);
  CHECK(ram.erase_calls == 0);
  CHECK(ram.program_calls == 0);
}

static void test_one_save_is_one_erase_and_257_page_programs(void) {
  ft_microcode_match match;
  flash_ram_init(&ram, &flash);
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  CHECK(ram.erase_calls == 1);
  CHECK(ram.program_calls == 257);
  CHECK(FT_MICROCODE_BYTES + RECORD_HEADER_BYTES == 65556);
}

static void check_next_save_with_the_power_on_works(void) {
  ft_microcode_match match;
  CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_LOADED);
  CHECK(memcmp(scratch, image_b, FT_MICROCODE_BYTES) == 0);
}

static void test_power_cut_in_second_save_keeps_the_first_image_whole(void) {
  ft_microcode_match match;
  static const int32_t cuts[] = {CUT_AT_THE_ERASE,
                                 0,
                                 1,
                                 2,
                                 64,
                                 128,
                                 255,
                                 CUT_AT_LAST_PAGE_AFTER_THE_IMAGE_LANDED};
  for(uint32_t i = 0; i < sizeof cuts / sizeof cuts[0]; i++) {
    int32_t cut = cuts[i];
    flash_ram_init(&ram, &flash);
    CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES,
                                  TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_SAVED);
    if(cut == CUT_AT_THE_ERASE) {
      ram.erases_before_cut_or_no_cut = 0;
    } else {
      ram.programs_before_cut_or_no_cut = cut;
    }
    CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES,
                                  TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_SAVE_FAILED);
    CHECK(ram.is_cut);
    flash_ram_reboot(&ram);
    CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_LOADED);
    if(cut == CUT_AT_LAST_PAGE_AFTER_THE_IMAGE_LANDED) {
      CHECK(memcmp(scratch, image_b, FT_MICROCODE_BYTES) == 0);
    } else {
      CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
    }
    check_next_save_with_the_power_on_works();
  }
}

static void test_image_dropped_from_the_list_is_not_used(void) {
  flash_ram_init(&ram, &flash);
  ft_microcode_match match;
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  CHECK(sc_microcode_store_load(&flash, scratch, LIST_WITHOUT_A, 1, &match) ==
        SC_MICROCODE_REJECTED);
  CHECK(match.result == FT_MICROCODE_UNKNOWN);
  CHECK(strcmp(match.sha256, SHA256_A) == 0);
  CHECK(sc_microcode_init(&state, &flash, LIST_WITHOUT_A, 1, scratch, &match) ==
        SC_MICROCODE_REJECTED);
  CHECK(sc_microcode_get_stored(&state) == NULL);
  sc_setup_reply reply = ask("GET", "/setup/microcode", NULL, 0);
  check_reply(&reply, 200,
              "{\"scanner\":\"none\",\"stored\":null,\"state\":\"idle\","
              "\"error\":null}");
}

static void test_loader_gets_no_dropped_image(void) {
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, 0);
  CHECK(sc_microcode_should_upload(&state, 0) == false);
}

static void test_copy_changed_under_its_crc_is_never_read(void) {
  ft_microcode_match match;
  CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  ram.bytes[SC_MICROCODE_STORE_OFFSET +
            SC_MICROCODE_STORE_COPY_BYTES +
            RECORD_HEADER_BYTES +
            5000] &= 0x0F;
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_LOADED);
  CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
  ram.is_read_failing = true;
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_LOAD_FAILED);
}

static void test_api_with_nothing_stored(void) {
  flash_ram_init(&ram, &flash);
  ft_microcode_match match;
  CHECK(sc_microcode_init(&state, &flash, TEST_LIST, TEST_COUNT, scratch,
                          &match) == SC_MICROCODE_NONE);
  sc_setup_reply reply = ask("GET", "/setup/microcode", NULL, 0);
  check_reply(&reply, 200,
              "{\"scanner\":\"none\",\"stored\":null,\"state\":\"idle\","
              "\"error\":null}");
  CHECK(strcmp(reply.content_type, "application/json") == 0);
  CHECK(reply.content_encoding == NULL);
  CHECK(reply.location == NULL);
}

static void test_each_reply_body_stays_in_the_buffer_its_caller_gave(void) {
  static uint8_t first_json[SC_MICROCODE_JSON_REPLY_MAX];
  static uint8_t second_json[SC_MICROCODE_JSON_REPLY_MAX];
  sc_setup_reply first;
  sc_setup_reply second;
  sc_microcode_handle(&state, "GET", "/nothing", NULL, 0, first_json, &first);
  sc_microcode_handle(&state, "PUT", "/setup/microcode", NULL, 0, second_json,
                      &second);
  CHECK(first.body == first_json);
  CHECK(second.body == second_json);
  check_reply(&first, 404, "{\"error\":\"not found\"}");
  check_reply(&second, 405, "{\"error\":\"method not allowed\"}");
}

static void test_root_serves_the_gzipped_page(void) {
  sc_setup_reply reply = ask("GET", "/", NULL, 0);
  CHECK(reply.status == 200);
  CHECK(reply.body == sc_microcode_page_gzip);
  CHECK(reply.body_length == sc_microcode_page_gzip_bytes);
  CHECK(strcmp(reply.content_encoding, "gzip") == 0);
  CHECK(strncmp(reply.content_type, "text/html", 9) == 0);
  CHECK(sc_microcode_page_gzip_bytes > 1000);
  CHECK(sc_microcode_page_gzip[0] == GZIP_MAGIC_FIRST &&
        sc_microcode_page_gzip[1] == GZIP_MAGIC_SECOND);
  reply = ask("GET", "/?x=1", NULL, 0);
  CHECK(reply.status == 200);
}

static void test_api_refusals_store_nothing(void) {
  sc_setup_reply reply = ask("POST", "/setup/microcode", image_a, 100);
  check_reply(&reply, 400, "{\"error\":\"size\",\"size\":100}");
  memcpy(scratch, image_a, FT_MICROCODE_BYTES);
  scratch[1000] ^= 1;
  reply = ask("POST", "/setup/microcode", scratch, FT_MICROCODE_BYTES);
  check_reply(&reply, 422,
              "{\"error\":\"unknown\",\"sha256\":\"" SHA256_A_FLIPPED "\"}");
  CHECK(ram.program_calls == 0);
  CHECK(sc_microcode_takes_body("POST", "/setup/microcode"));
  CHECK(sc_microcode_takes_body("POST", "/setup/microcode?a"));
  CHECK(sc_microcode_takes_body("GET", "/setup/microcode") == false);
  CHECK(sc_microcode_takes_body("POST", "/") == false);
  CHECK(sc_microcode_refuse_size(70000, reply_json, &reply));
  check_reply(&reply, 400, "{\"error\":\"size\",\"size\":70000}");
  CHECK(sc_microcode_refuse_size(0, reply_json, &reply));
  check_reply(&reply, 400, "{\"error\":\"size\",\"size\":0}");
  CHECK(sc_microcode_refuse_size(FT_MICROCODE_BYTES, reply_json, &reply) ==
        false);
  sc_microcode_refuse_busy("busy: a \"USB\" host", reply_json, &reply);
  check_reply(&reply, 409, "{\"error\":\"busy: a \\\"USB\\\" host\"}");
  reply = ask("GET", "/nothing", NULL, 0);
  check_reply(&reply, 404, "{\"error\":\"not found\"}");
  reply = ask("PUT", "/setup/microcode", NULL, 0);
  check_reply(&reply, 405, "{\"error\":\"method not allowed\"}");
  reply = ask("POST", "/", NULL, 0);
  check_reply(&reply, 405, "{\"error\":\"method not allowed\"}");
}

static void test_stored_with_no_scanner_is_kept_and_asks_a_probe(void) {
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_NONE, 0);
  CHECK(sc_microcode_is_probe_due(&state, 1) == false);
  sc_setup_reply reply =
    ask("POST", "/setup/microcode", image_a, FT_MICROCODE_BYTES);
  check_reply(&reply, 202,
              "{\"stored\":{\"sha256\":\"" SHA256_A
              "\",\"version\":\"synthetic A (tests only)\","
              "\"models\":\"the RAM flash\"},\"uploading\":false}");
  CHECK(sc_microcode_is_probe_due(&state, 1));
  reply = ask("GET", "/setup/microcode", NULL, 0);
  check_reply(&reply, 200,
              "{\"scanner\":\"none\",\"stored\":{\"sha256\":\"" SHA256_A
              "\",\"version\":\"synthetic A (tests only)\","
              "\"models\":\"the RAM flash\"},\"state\":\"idle\","
              "\"error\":null}");
}

static void test_stored_image_survives_a_reboot(void) {
  ft_microcode_match match;
  CHECK(sc_microcode_init(&state, &flash, TEST_LIST, TEST_COUNT, scratch,
                          &match) == SC_MICROCODE_LOADED);
  CHECK(sc_microcode_get_stored(&state) == &TEST_LIST[0]);
  CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
}

static void test_post_to_loader_uploads_at_once_and_fails_without_loader(void) {
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, 10);
  sc_setup_reply reply =
    ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
  check_reply(&reply, 202,
              "{\"stored\":{\"sha256\":\"" SHA256_B
              "\",\"version\":\"synthetic B (tests only)\","
              "\"models\":\"the RAM flash\"},\"uploading\":true}");
  CHECK(sc_microcode_get_upload(&state) == SC_MICROCODE_UPLOADING);
  reply = ask("GET", "/setup/microcode", NULL, 0);
  CHECK(strstr(body_text(&reply), "\"state\":\"uploading\"") != NULL);
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_NONE, 20);
  CHECK(sc_microcode_get_upload(&state) == SC_MICROCODE_FAILED);
  reply = ask("GET", "/setup/microcode", NULL, 0);
  CHECK(strstr(body_text(&reply),
               "\"state\":\"failed\",\"error\":\"no scanner answered") != NULL);
}

static void test_upload_that_meets_the_running_microcode_is_over(void) {
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, 30);
  sc_setup_reply reply =
    ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
  CHECK(reply.status == 202);
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_RUNNING, 40);
  CHECK(sc_microcode_get_upload(&state) == SC_MICROCODE_IDLE);
}

static void test_post_while_the_microcode_runs_only_stores(void) {
  sc_setup_reply reply =
    ask("POST", "/setup/microcode", image_a, FT_MICROCODE_BYTES);
  CHECK(reply.status == 202);
  CHECK(strstr(body_text(&reply), "\"uploading\":false") != NULL);
}

static void test_failed_upload_reason_is_escaped_non_ascii_as_question(void) {
  sc_microcode_note_upload(&state, SC_MICROCODE_FAILED,
                           "product \"SCSI\\Loader\"\n\xe9", 50);
  sc_setup_reply reply = ask("GET", "/setup/microcode", NULL, 0);
  CHECK(strstr(body_text(&reply),
               "\"error\":\"product \\\"SCSI\\\\Loader\\\"??\"}") != NULL);
}

static void test_busy_reason_too_long_for_a_reply_says_reply_too_long(void) {
  char reason[SC_MICROCODE_JSON_REPLY_MAX + 1];
  memset(reason, 'x', sizeof reason - 1);
  reason[sizeof reason - 1] = 0;
  sc_setup_reply reply;
  sc_microcode_refuse_busy(reason, reply_json, &reply);
  check_reply(&reply, 409, "{\"error\":\"reply too long\"}");
}

static void test_failed_upload_error_is_cut_to_error_max(void) {
  char error[SC_MICROCODE_ERROR_MAX + 50];
  memset(error, 'e', sizeof error - 1);
  error[sizeof error - 1] = 0;
  sc_microcode_note_upload(&state, SC_MICROCODE_FAILED, error, 60);
  sc_setup_reply reply = ask("GET", "/setup/microcode", NULL, 0);
  const char* text = strstr(body_text(&reply), "\"error\":\"");
  CHECK(text != NULL);
  text += strlen("\"error\":\"");
  CHECK(strspn(text, "e") == SC_MICROCODE_ERROR_MAX - 1);
  CHECK(text[SC_MICROCODE_ERROR_MAX - 1] == '"');
}

static void test_flash_failure_is_500_and_the_stored_image_stays(void) {
  ft_microcode_match match;
  ram.is_read_failing = true;
  sc_setup_reply reply =
    ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
  check_reply(&reply, 500, "{\"error\":\"cannot store the microcode\"}");
  ram.is_read_failing = false;
  CHECK(sc_microcode_get_stored(&state) == &TEST_LIST[0]);
  CHECK(sc_microcode_load(&state, scratch, &match) == SC_MICROCODE_LOADED);
  CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
}

static void test_first_probe_at_once_then_every_probe_period_across_wrap(void) {
  flash_ram_init(&ram, &flash);
  ft_microcode_match match;
  sc_microcode_init(&state, &flash, TEST_LIST, TEST_COUNT, scratch, &match);
  uint32_t start = 0xFFFFF000u;
  g_cadence_start_ms = start;
  CHECK(sc_microcode_is_probe_due(&state, start));
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, start);
  CHECK(sc_microcode_is_probe_due(&state, start + 9999) == false);
  CHECK(sc_microcode_is_probe_due(&state, start + 10000));
  sc_microcode_ask_probe(&state);
  CHECK(sc_microcode_is_probe_due(&state, start + 1));
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, start);
}

static void test_nothing_stored_means_no_upload(void) {
  uint32_t start = g_cadence_start_ms;
  ft_microcode_match match;
  CHECK(sc_microcode_should_upload(&state, start) == false);
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  sc_microcode_init(&state, &flash, TEST_LIST, TEST_COUNT, scratch, &match);
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, start);
  CHECK(sc_microcode_should_upload(&state, start));
}

static void test_failures_retried_then_none_until_scanner_seen_otherwise(void) {
  uint32_t now = g_cadence_start_ms;
  for(uint32_t attempt = 0; attempt < SC_MICROCODE_ATTEMPTS; attempt++) {
    CHECK(sc_microcode_should_upload(&state, now));
    sc_microcode_note_upload(&state, SC_MICROCODE_UPLOADING, NULL, now);
    sc_microcode_note_upload(&state, SC_MICROCODE_FAILED, NULL, now + 5);
    CHECK(sc_microcode_get_upload(&state) == SC_MICROCODE_FAILED);
    sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, now + 6);
    CHECK(sc_microcode_should_upload(&state, now + 5 + 59999) == false);
    now = now + 5 + SC_MICROCODE_RETRY_MS;
  }
  CHECK(sc_microcode_should_upload(&state, now + 1000000) == false);
  sc_setup_reply reply = ask("GET", "/setup/microcode", NULL, 0);
  CHECK(strstr(body_text(&reply), "the microcode upload failed") != NULL);
  g_cadence_now_ms = now;
}

static void test_power_cycled_back_as_the_loader_tries_again(void) {
  uint32_t now = g_cadence_now_ms;
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_NONE, now);
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, now);
  CHECK(sc_microcode_should_upload(&state, now));
}

static void test_new_image_gives_the_tries_back(void) {
  uint32_t now = g_cadence_now_ms;
  for(uint32_t attempt = 0; attempt < SC_MICROCODE_ATTEMPTS; attempt++)
    sc_microcode_note_upload(&state, SC_MICROCODE_FAILED, "x", now);
  CHECK(sc_microcode_should_upload(&state, now + SC_MICROCODE_RETRY_MS) ==
        false);
  sc_setup_reply reply =
    ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
  CHECK(reply.status == 202);
  CHECK(sc_microcode_should_upload(&state, now));
}

static void test_running_microcode_needs_no_upload(void) {
  uint32_t now = g_cadence_now_ms;
  sc_microcode_note_upload(&state, SC_MICROCODE_IDLE, NULL, now);
  CHECK(sc_microcode_get_scanner(&state) == SC_MICROCODE_SCANNER_RUNNING);
  CHECK(sc_microcode_should_upload(&state, now) == false);
  sc_setup_reply reply = ask("GET", "/setup/microcode", NULL, 0);
  CHECK(strstr(body_text(&reply),
               "{\"scanner\":\"microcode\",\"stored\":{\"sha256\":\"" SHA256_B
               "\"") != NULL);
  CHECK(strstr(body_text(&reply), "\"state\":\"idle\",\"error\":null}") !=
        NULL);
}

int main(void) {
  make_images();
  test_round_trip();
  test_copy_a_is_magic_then_image_and_nothing_else_touched();
  test_second_image_goes_to_copy_b_and_copy_a_stays();
  test_refusals_write_nothing();
  test_one_save_is_one_erase_and_257_page_programs();
  test_power_cut_in_second_save_keeps_the_first_image_whole();
  test_image_dropped_from_the_list_is_not_used();
  test_loader_gets_no_dropped_image();
  test_copy_changed_under_its_crc_is_never_read();
  test_api_with_nothing_stored();
  test_each_reply_body_stays_in_the_buffer_its_caller_gave();
  test_root_serves_the_gzipped_page();
  test_api_refusals_store_nothing();
  test_stored_with_no_scanner_is_kept_and_asks_a_probe();
  test_stored_image_survives_a_reboot();
  test_post_to_loader_uploads_at_once_and_fails_without_loader();
  test_upload_that_meets_the_running_microcode_is_over();
  test_post_while_the_microcode_runs_only_stores();
  test_failed_upload_reason_is_escaped_non_ascii_as_question();
  test_busy_reason_too_long_for_a_reply_says_reply_too_long();
  test_failed_upload_error_is_cut_to_error_max();
  test_flash_failure_is_500_and_the_stored_image_stays();
  test_first_probe_at_once_then_every_probe_period_across_wrap();
  test_nothing_stored_means_no_upload();
  test_failures_retried_then_none_until_scanner_seen_otherwise();
  test_power_cycled_back_as_the_loader_tries_again();
  test_new_image_gives_the_tries_back();
  test_running_microcode_needs_no_upload();
  printf("test_microcode: %d checks ok\n", ft_checks);
  return 0;
}
