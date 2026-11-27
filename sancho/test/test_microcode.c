/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scanner section (sc_microcode_store) and the microcode step's API
 * and cadence (sc_microcode) on a RAM flash. Synthetic 64 KiB images
 * only, with their hashes on a test-only list: no MICROCOD file is ever
 * used in a test. */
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

/* image A: byte i = ((i * 7 + 3) XOR (i >> 8)) & 0xff, the image
 * ftwebd_fake's tests use; image B: ((i * 13 + 5) XOR (i >> 7)) & 0xff.
 * Their sha256s, pinned (worked out with Python's hashlib). */
#define SHA256_A \
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4"
#define SHA256_B \
  "2f9b6840ed07a3e02f033ef7abf059c90f097be7dd1882be9facf66d17de7a08"
/* image A with bit 0 of byte 1000 flipped: right size, on no list */
#define SHA256_A_FLIPPED \
  "fd11e8b03a709df1521a0e5572aba5704e903849f715d84d87e9ce7caeed3064"

static const ft_microcode_entry TEST_LIST[] = {
  {SHA256_A, "synthetic A (tests only)", "the RAM flash"},
  {SHA256_B, "synthetic B (tests only)", "the RAM flash"},
};
static const uint32_t TEST_COUNT = sizeof TEST_LIST / sizeof TEST_LIST[0];
/* the list after a release that dropped image A */
static const ft_microcode_entry LIST_WITHOUT_A[] = {
  {SHA256_B, "synthetic B (tests only)", "the RAM flash"},
};

static flash_ram ram;
static sc_flash flash;
static uint8_t image_a[FT_MICROCODE_BYTES];
static uint8_t image_b[FT_MICROCODE_BYTES];
static uint8_t scratch[FT_MICROCODE_BYTES];
static sc_microcode state;

static void make_images(void) {
  for(uint32_t i = 0; i < FT_MICROCODE_BYTES; i++) {
    image_a[i] = (uint8_t)(((i * 7 + 3) ^ (i >> 8)) & 0xff);
    image_b[i] = (uint8_t)(((i * 13 + 5) ^ (i >> 7)) & 0xff);
  }
}

/* true when every byte of the RAM flash from start to end is erased */
static bool is_erased(uint32_t start, uint32_t end) {
  for(uint32_t i = start; i < end; i++) {
    if(ram.bytes[i] != 0xFF) return false;
  }
  return true;
}

/* reply's body as a NUL-terminated string (the test's own copy) */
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
  sc_microcode_handle(&state, method, path, body, length, 0, &reply);
  return reply;
}

/* ---- the store -------------------------------------------------------- */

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
  /* copy A at 0x10000: sc_record's magic, then the image after its
   * 20-byte header; nothing outside the section was touched */
  CHECK(memcmp(ram.bytes + SC_MICROCODE_STORE_OFFSET, "SCRD", 4) == 0);
  CHECK(memcmp(ram.bytes + SC_MICROCODE_STORE_OFFSET + 20, image_a,
               FT_MICROCODE_BYTES) == 0);
  CHECK(is_erased(0, SC_MICROCODE_STORE_OFFSET));
  uint32_t section_end =
    SC_MICROCODE_STORE_OFFSET + 2 * SC_MICROCODE_STORE_COPY_BYTES;
  CHECK(section_end == 0x32000u);
  CHECK(is_erased(section_end, FLASH_RAM_BYTES));

  /* a second image goes to copy B; A's bytes stay until the third */
  CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  CHECK(memcmp(ram.bytes +
                 SC_MICROCODE_STORE_OFFSET +
                 SC_MICROCODE_STORE_COPY_BYTES +
                 20,
               image_b, FT_MICROCODE_BYTES) == 0);
  CHECK(memcmp(ram.bytes + SC_MICROCODE_STORE_OFFSET + 20, image_a,
               FT_MICROCODE_BYTES) == 0);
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
  /* libft's own list holds no synthetic image */
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES,
                                ft_microcode_known, ft_microcode_known_count,
                                &match) == SC_MICROCODE_SAVE_REFUSED);
  CHECK(ram.erases == 0);
  CHECK(ram.programs == 0);
}

/* A power cut during the second save, at its erase and at programs
 * spread over the copy (the header's page, the payload, the last page):
 * after the reboot a whole image is stored, the first one unless the
 * cut came when every byte of the second had landed. */
static void test_power_cut_keeps_old_image(void) {
  ft_microcode_match match;
  /* how many erases and programs one save takes */
  flash_ram_init(&ram, &flash);
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  /* sc_record erases the copy's sectors in one call; 65556 bytes are
   * 257 pages of 256 */
  CHECK(ram.erases == 1);
  CHECK(ram.programs == 257);
  /* the cuts: -1 is the erase, the others the program of that page */
  static const int32_t cuts[] = {-1, 0, 1, 2, 64, 128, 255, 256};
  for(uint32_t i = 0; i < sizeof cuts / sizeof cuts[0]; i++) {
    int32_t cut = cuts[i];
    flash_ram_init(&ram, &flash);
    CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES,
                                  TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_SAVED);
    if(cut < 0) {
      ram.erases_left = 0;
    } else {
      ram.programs_left = cut;
    }
    CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES,
                                  TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_SAVE_FAILED);
    CHECK(ram.is_cut);
    flash_ram_reboot(&ram);
    CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_LOADED);
    /* the last page holds only the image's last 20 bytes, in its first
     * half, which lands before the cut: the new copy is whole */
    if(cut == 256) {
      CHECK(memcmp(scratch, image_b, FT_MICROCODE_BYTES) == 0);
    } else {
      CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
    }
    /* and the next save, with the power on, works */
    CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES,
                                  TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_SAVED);
    CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                  &match) == SC_MICROCODE_LOADED);
    CHECK(memcmp(scratch, image_b, FT_MICROCODE_BYTES) == 0);
  }
}

/* A stored image the known list no longer has is not used (load and
 * init), and a broken copy falls back to the other one. */
static void test_stale_image_not_used(void) {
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
  /* a loader now gets nothing */
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, 0);
  CHECK(sc_microcode_should_upload(&state, 0) == false);

  /* a copy whose bytes changed under its CRC is never read */
  CHECK(sc_microcode_store_save(&flash, image_b, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  ram.bytes
    [SC_MICROCODE_STORE_OFFSET + SC_MICROCODE_STORE_COPY_BYTES + 20 + 5000] &=
    0x0F;
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_LOADED);
  CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
  ram.is_read_failing = true;
  CHECK(sc_microcode_store_load(&flash, scratch, TEST_LIST, TEST_COUNT,
                                &match) == SC_MICROCODE_LOAD_FAILED);
}

/* ---- the API (plan S4) ------------------------------------------------ */

static void test_api(void) {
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

  /* the page */
  reply = ask("GET", "/", NULL, 0);
  CHECK(reply.status == 200);
  CHECK(reply.body == sc_microcode_page);
  CHECK(reply.body_length == sc_microcode_page_bytes);
  CHECK(strcmp(reply.content_encoding, "gzip") == 0);
  CHECK(strncmp(reply.content_type, "text/html", 9) == 0);
  /* gzip's magic */
  CHECK(sc_microcode_page_bytes > 1000);
  CHECK(sc_microcode_page[0] == 0x1f && sc_microcode_page[1] == 0x8b);
  reply = ask("GET", "/?x=1", NULL, 0);
  CHECK(reply.status == 200);

  /* refusals: nothing stored */
  reply = ask("POST", "/setup/microcode", image_a, 100);
  check_reply(&reply, 400, "{\"error\":\"size\",\"size\":100}");
  memcpy(scratch, image_a, FT_MICROCODE_BYTES);
  scratch[1000] ^= 1;
  reply = ask("POST", "/setup/microcode", scratch, FT_MICROCODE_BYTES);
  check_reply(&reply, 422,
              "{\"error\":\"unknown\",\"sha256\":\"" SHA256_A_FLIPPED "\"}");
  CHECK(ram.programs == 0);
  CHECK(sc_microcode_takes_body("POST", "/setup/microcode"));
  CHECK(sc_microcode_takes_body("POST", "/setup/microcode?a"));
  CHECK(sc_microcode_takes_body("GET", "/setup/microcode") == false);
  CHECK(sc_microcode_takes_body("POST", "/") == false);
  CHECK(sc_microcode_refuse_size(&state, 70000, &reply));
  check_reply(&reply, 400, "{\"error\":\"size\",\"size\":70000}");
  CHECK(sc_microcode_refuse_size(&state, 0, &reply));
  check_reply(&reply, 400, "{\"error\":\"size\",\"size\":0}");
  CHECK(sc_microcode_refuse_size(&state, FT_MICROCODE_BYTES, &reply) == false);
  sc_microcode_refuse_busy(&state, "busy: a \"USB\" host", &reply);
  check_reply(&reply, 409, "{\"error\":\"busy: a \\\"USB\\\" host\"}");
  reply = ask("GET", "/nothing", NULL, 0);
  check_reply(&reply, 404, "{\"error\":\"not found\"}");
  reply = ask("PUT", "/setup/microcode", NULL, 0);
  check_reply(&reply, 405, "{\"error\":\"method not allowed\"}");
  reply = ask("POST", "/", NULL, 0);
  check_reply(&reply, 405, "{\"error\":\"method not allowed\"}");

  /* stored with no scanner: kept, not uploading, a probe asked */
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_NONE, 0);
  CHECK(sc_microcode_is_probe_due(&state, 1) == false);
  reply = ask("POST", "/setup/microcode", image_a, FT_MICROCODE_BYTES);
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
  /* it survives a reboot */
  CHECK(sc_microcode_init(&state, &flash, TEST_LIST, TEST_COUNT, scratch,
                          &match) == SC_MICROCODE_LOADED);
  CHECK(sc_microcode_get_stored(&state) == &TEST_LIST[0]);
  CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);

  /* to the loader: uploading at once; no loader at the next probe ends
   * it as failed */
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, 10);
  reply = ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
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
  /* an asked upload that meets the microcode running is over */
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, 30);
  reply = ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
  CHECK(reply.status == 202);
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_RUNNING, 40);
  CHECK(sc_microcode_get_upload(&state) == SC_MICROCODE_IDLE);
  /* the microcode runs: stored only */
  reply = ask("POST", "/setup/microcode", image_a, FT_MICROCODE_BYTES);
  CHECK(reply.status == 202);
  CHECK(strstr(body_text(&reply), "\"uploading\":false") != NULL);

  /* a failed upload's reason, escaped; non-ASCII bytes become '?' */
  sc_microcode_note_upload(&state, SC_MICROCODE_FAILED,
                           "product \"SCSI\\Loader\"\n\xe9", 50);
  reply = ask("GET", "/setup/microcode", NULL, 0);
  CHECK(strstr(body_text(&reply),
               "\"error\":\"product \\\"SCSI\\\\Loader\\\"??\"}") != NULL);

  /* the flash fails: 500, the stored image stays */
  ram.is_read_failing = true;
  reply = ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
  check_reply(&reply, 500, "{\"error\":\"cannot store the microcode\"}");
  ram.is_read_failing = false;
  CHECK(sc_microcode_get_stored(&state) == &TEST_LIST[0]);
  CHECK(sc_microcode_load(&state, scratch, &match) == SC_MICROCODE_LOADED);
  CHECK(memcmp(scratch, image_a, FT_MICROCODE_BYTES) == 0);
}

/* ---- the cadence ------------------------------------------------------ */

static void test_cadence(void) {
  flash_ram_init(&ram, &flash);
  ft_microcode_match match;
  sc_microcode_init(&state, &flash, TEST_LIST, TEST_COUNT, scratch, &match);
  /* the first probe at once; then every SC_MICROCODE_PROBE_MS, also
   * across the clock's wrap */
  uint32_t start = 0xFFFFF000u;
  CHECK(sc_microcode_is_probe_due(&state, start));
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, start);
  CHECK(sc_microcode_is_probe_due(&state, start + 9999) == false);
  CHECK(sc_microcode_is_probe_due(&state, start + 10000));
  sc_microcode_ask_probe(&state);
  CHECK(sc_microcode_is_probe_due(&state, start + 1));
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, start);

  /* nothing stored: no upload */
  CHECK(sc_microcode_should_upload(&state, start) == false);
  CHECK(sc_microcode_store_save(&flash, image_a, FT_MICROCODE_BYTES, TEST_LIST,
                                TEST_COUNT, &match) == SC_MICROCODE_SAVED);
  sc_microcode_init(&state, &flash, TEST_LIST, TEST_COUNT, scratch, &match);
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, start);
  CHECK(sc_microcode_should_upload(&state, start));

  /* three failures, each retried SC_MICROCODE_RETRY_MS later; then not
   * until the scanner was seen as something else */
  uint32_t now = start;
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
  /* power-cycled (nothing answers), back as the loader: tries again */
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_NONE, now);
  sc_microcode_note_scanner(&state, SC_MICROCODE_SCANNER_LOADER, now);
  CHECK(sc_microcode_should_upload(&state, now));
  /* a new image also gives the tries back */
  for(uint32_t attempt = 0; attempt < SC_MICROCODE_ATTEMPTS; attempt++)
    sc_microcode_note_upload(&state, SC_MICROCODE_FAILED, "x", now);
  CHECK(sc_microcode_should_upload(&state, now + SC_MICROCODE_RETRY_MS) ==
        false);
  reply = ask("POST", "/setup/microcode", image_b, FT_MICROCODE_BYTES);
  CHECK(reply.status == 202);
  CHECK(sc_microcode_should_upload(&state, now));
  /* done: the microcode runs, no upload */
  sc_microcode_note_upload(&state, SC_MICROCODE_IDLE, NULL, now);
  CHECK(sc_microcode_get_scanner(&state) == SC_MICROCODE_SCANNER_RUNNING);
  CHECK(sc_microcode_should_upload(&state, now) == false);
  reply = ask("GET", "/setup/microcode", NULL, 0);
  CHECK(strstr(body_text(&reply),
               "{\"scanner\":\"microcode\",\"stored\":{\"sha256\":\"" SHA256_B
               "\"") != NULL);
  CHECK(strstr(body_text(&reply), "\"state\":\"idle\",\"error\":null}") !=
        NULL);
}

int main(void) {
  make_images();
  test_round_trip();
  test_refusals_write_nothing();
  test_power_cut_keeps_old_image();
  test_stale_image_not_used();
  test_api();
  test_cadence();
  printf("test_microcode: %d checks ok\n", ft_checks);
  return 0;
}
