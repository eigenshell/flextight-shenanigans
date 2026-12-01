/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <psa/crypto.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_flash.h"
#include "sc_slot.h"
#include "sc_update.h"
#include "sc_update_psa.h"
#include "test/ftest.h"

static const char RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY[] =
  "sancho-update 1\n"
  "version 1.0.0-alpha2\n"
  "build 380\n"
  "channel release\n"
  "size 5000\n"
  "sha256 1b5c855ff1052578ee7d262a7a7b784281ff77178d83435e3fc858874e8a5b10\n"
  "url https://update.example.org/sancho/release/sancho-1.0.0-alpha2.bin\n"
  "changelog quixote: update prompt\n"
  "changelog libft: 4800 ppi \xc2\xb7 6300 ppi\n"
  "sig c08a198a845d8a3e4c6b31a3b1598948e6f00d29ed1788b565279ffa172cafff"
  "59a6aa4c7ffe54ca39ea11ccf16c8cb79a0729d5331547d0c1aeab3fb5b094a1\n";
#define MANIFEST_SIGNED_BYTES 286
static const uint8_t PUBLIC_KEY[SC_UPDATE_PUBLIC_KEY_BYTES] = {
  0x04, 0x45, 0x38, 0xa9, 0xf1, 0x80, 0x2f, 0x1a, 0x2c, 0xe6, 0xe8, 0xb0, 0x88,
  0xe3, 0x3c, 0x98, 0xe7, 0xf4, 0xe6, 0x3b, 0xac, 0x16, 0x66, 0x81, 0x60, 0x4b,
  0x17, 0x17, 0x3f, 0x0b, 0x0b, 0x76, 0xd2, 0xee, 0x64, 0x8a, 0x54, 0x5a, 0x47,
  0x42, 0xb9, 0x66, 0xbc, 0x2b, 0xf8, 0x6a, 0xd8, 0xbe, 0x03, 0x3e, 0x50, 0xe6,
  0xaa, 0xaf, 0x31, 0xd0, 0xe0, 0x50, 0xb3, 0x9c, 0x65, 0x7c, 0x9c, 0xe9, 0x2c};
#define IMAGE_BYTES 5000
#define MANIFEST_BUILD 380
#define RUNNING_OLDER_BUILD 372
#define RUNNING_NEWER_BUILD 400
#define CHANGELOG "quixote: update prompt\nlibft: 4800 ppi \xc2\xb7 6300 ppi"

#define SECTOR_BYTES 4096
#define PAGE_BYTES 256
#define REGION_SECTORS 4
#define REGION_BYTES (REGION_SECTORS * SECTOR_BYTES)
#define UNTOUCHED_BYTE 0xA5
#define LYING_PROGRAM_BIT_LEFT_SET 0x10
#define IMAGE_MAX REGION_BYTES
#define TEXT_MAX (2 * SC_UPDATE_MANIFEST_MAX)

static sc_update_psa g_psa;

static void make_image(uint8_t* image, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    image[i] = (uint8_t)(i * 7 + (i >> 8));
  }
}

static void hash_bytes(const uint8_t* data, uint32_t length,
                       uint8_t digest[SC_SHA256_BYTES]) {
  const sc_sha256* sha256 = &g_psa.sha256;
  CHECK(sha256->start(sha256->context) == 0);
  CHECK(sha256->add(sha256->context, data, length) == 0);
  CHECK(sha256->finish(sha256->context, digest) == 0);
}

typedef struct fake_flash {
  uint8_t bytes[REGION_BYTES];
  uint32_t reads, erases, programs;
  uint32_t read_call_that_fails, erase_call_that_fails;
  uint32_t program_call_that_fails;
  uint32_t program_call_that_lies;
  bool is_flash_rule_broken;
} fake_flash;

static fake_flash g_fake;

static bool is_inside(uint32_t offset, uint32_t length) {
  return offset <= REGION_BYTES && length <= REGION_BYTES - offset;
}

static int32_t fake_read(void* ctx, uint32_t offset, void* out,
                         uint32_t length) {
  fake_flash* fake = ctx;
  fake->reads++;
  if(is_inside(offset, length) == false) {
    fake->is_flash_rule_broken = true;
    return -1;
  }
  if(fake->reads == fake->read_call_that_fails) return -1;
  memcpy(out, fake->bytes + offset, length);
  return 0;
}

static int32_t fake_erase(void* ctx, uint32_t offset, uint32_t length) {
  fake_flash* fake = ctx;
  fake->erases++;
  if(is_inside(offset, length) == false ||
     offset % SECTOR_BYTES != 0 ||
     length % SECTOR_BYTES != 0) {
    fake->is_flash_rule_broken = true;
    return -1;
  }
  if(fake->erases == fake->erase_call_that_fails) return -1;
  memset(fake->bytes + offset, 0xFF, length);
  return 0;
}

static int32_t fake_program(void* ctx, uint32_t offset, const void* data,
                            uint32_t length) {
  fake_flash* fake = ctx;
  fake->programs++;
  if(is_inside(offset, length) == false ||
     offset % PAGE_BYTES != 0 ||
     length % PAGE_BYTES != 0) {
    fake->is_flash_rule_broken = true;
    return -1;
  }
  for(uint32_t i = 0; i < length; i++) {
    if(fake->bytes[offset + i] != 0xFF) fake->is_flash_rule_broken = true;
  }
  if(fake->programs == fake->program_call_that_fails) return -1;
  memcpy(fake->bytes + offset, data, length);
  if(fake->programs == fake->program_call_that_lies) {
    fake->bytes[offset + 3] ^= LYING_PROGRAM_BIT_LEFT_SET;
  }
  return 0;
}

static sc_flash make_untouched_region(void) {
  memset(&g_fake, 0, sizeof g_fake);
  memset(g_fake.bytes, UNTOUCHED_BYTE, sizeof g_fake.bytes);
  sc_flash slot = {fake_read,    fake_erase,   fake_program, &g_fake,
                   REGION_BYTES, SECTOR_BYTES, PAGE_BYTES};
  return slot;
}

static void check_erased_up_to(uint32_t touched_bytes) {
  CHECK(g_fake.is_flash_rule_broken == false);
  for(uint32_t i = 0; i < REGION_BYTES; i++) {
    uint8_t expected = i < touched_bytes ? 0xFF : UNTOUCHED_BYTE;
    if(g_fake.bytes[i] != expected) {
      fprintf(stderr, "byte %u is 0x%02x, not 0x%02x\n", (unsigned)i,
              g_fake.bytes[i], expected);
      CHECK(false);
    }
  }
}

static uint32_t edit(const char* from, const char* to, char out[TEXT_MAX]) {
  const char* at =
    strstr(RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY, from);
  CHECK(at != NULL);
  size_t head = (size_t)(at - RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY);
  size_t tail = strlen(at + strlen(from));
  size_t edited_length_under_text_max = head + strlen(to) + tail;
  CHECK(edited_length_under_text_max < TEXT_MAX);
  memcpy(out, RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY, head);
  memcpy(out + head, to, strlen(to));
  memcpy(out + head + strlen(to), at + strlen(from), tail + 1);
  return (uint32_t)edited_length_under_text_max;
}

static sc_update_manifest g_manifest;

static void check_refused(const char* text, uint32_t length,
                          const char* message_part) {
  ft_err error = {""};
  if(sc_update_parse_manifest(text, length, &g_manifest, &error) != -1) {
    fprintf(stderr, "not refused:\n%.*s\n", (int)length, text);
    CHECK(false);
  }
  if(strstr(error.message, message_part) == NULL) {
    fprintf(stderr, "refused as \"%s\", not \"%s\"\n", error.message,
            message_part);
    CHECK(false);
  }
}

static void check_edit_refused(const char* from, const char* to,
                               const char* message_part) {
  char text[TEXT_MAX];
  uint32_t length = edit(from, to, text);
  check_refused(text, length, message_part);
}

static void test_parse_good(void) {
  ft_err error = {""};
  uint8_t image[IMAGE_BYTES];
  uint8_t digest[SC_SHA256_BYTES];
  CHECK(sc_update_parse_manifest(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1,
          &g_manifest, &error) == 0);
  CHECK(strcmp(g_manifest.version, "1.0.0-alpha2") == 0);
  CHECK(g_manifest.build == MANIFEST_BUILD);
  CHECK(g_manifest.channel == SC_UPDATE_CHANNEL_RELEASE);
  CHECK(g_manifest.size_bytes == IMAGE_BYTES);
  CHECK(strcmp(g_manifest.url,
               "https://update.example.org/sancho/release/"
               "sancho-1.0.0-alpha2.bin") == 0);
  CHECK(strcmp(g_manifest.changelog, CHANGELOG) == 0);
  CHECK(g_manifest.signed_bytes == MANIFEST_SIGNED_BYTES);
  CHECK(memcmp(RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY +
                 MANIFEST_SIGNED_BYTES,
               "sig ", 4) == 0);
  CHECK(g_manifest.signature[0] == 0xc0 && g_manifest.signature[63] == 0xa1);
  make_image(image, IMAGE_BYTES);
  hash_bytes(image, IMAGE_BYTES, digest);
  CHECK(memcmp(digest, g_manifest.sha256, SC_SHA256_BYTES) == 0);
}

static void test_parse_no_changelog_at_all(void) {
  ft_err error = {""};
  char text[TEXT_MAX];
  uint32_t length = edit(
    "changelog quixote: update prompt\n"
    "changelog libft: 4800 ppi \xc2\xb7 6300 ppi\n",
    "", text);
  CHECK(sc_update_parse_manifest(text, length, &g_manifest, &error) == 0);
  CHECK(g_manifest.changelog[0] == 0);
}

static void test_parse_the_largest_size_and_build(void) {
  ft_err error = {""};
  char text[TEXT_MAX];
  uint32_t length = edit("size 5000\n", "size 4294967295\n", text);
  CHECK(sc_update_parse_manifest(text, length, &g_manifest, &error) == 0);
  CHECK(g_manifest.size_bytes == UINT32_MAX);
  length = edit("build 380\n", "build 4294967295\n", text);
  CHECK(sc_update_parse_manifest(text, length, &g_manifest, &error) == 0);
  CHECK(g_manifest.build == UINT32_MAX);
  CHECK(sc_update_channel_from_name("main", &g_manifest.channel) == 0);
  CHECK(g_manifest.channel == SC_UPDATE_CHANNEL_MAIN);
  CHECK(sc_update_channel_from_name("beta", &g_manifest.channel) == -1);
  CHECK(strcmp(sc_update_channel_name(SC_UPDATE_CHANNEL_RELEASE), "release") ==
        0);
}

static void test_parse_refused(void) {
  uint32_t length = sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1;
  check_refused(RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY, 0, "0 bytes");
  check_refused(RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY, length - 1,
                "no newline");
  check_edit_refused("sancho-update 1", "sancho-update 2", "line 1");
  check_edit_refused("version 1.0.0-alpha2\nbuild 380\n",
                     "build 380\nversion 1.0.0-alpha2\n",
                     "line 2: expected \"version\"");
  check_edit_refused("build 380\n", "", "line 3: expected \"build\"");
  check_edit_refused("size 5000\n", "", "line 5: expected \"size\"");
  check_edit_refused("url https://update.example.org/", "link https://",
                     "line 7: expected \"url\"");
  check_edit_refused("version 1.0.0-alpha2\n",
                     "version 1.0.0-alpha2\nversion 1.0.0-alpha3\n",
                     "line 3: expected \"build\"");
  check_edit_refused("changelog quixote", "flavour quixote",
                     "line 8: expected \"changelog\" or \"sig\"");
  check_edit_refused("size 5000\n", "size 5000\r\n", "bad size value");
  check_edit_refused("size 5000\n", "size 5000\n\n", "expected \"sha256\"");
}

static void test_parse_refuses_a_nul_inside_a_value(void) {
  char text[TEXT_MAX];
  uint32_t length = edit("1.0.0-alpha2\n", "1.0#0-alpha2\n", text);
  *strchr(text, '#') = 0;
  check_refused(text, length, "bad version");
}

static void test_parse_refuses_bad_values(void) {
  check_edit_refused("1.0.0-alpha2\n", "1.0.0/alpha2\n", "bad version");
  check_edit_refused("1.0.0-alpha2\n",
                     "1.0.0-alpha2-01234567890123456789012345678901234\n",
                     "version too long");
  check_edit_refused("channel release", "channel beta", "unknown channel");
  check_edit_refused("channel release", "channel releases", "unknown channel");
  check_edit_refused("build 380", "build 0", "bad build");
  check_edit_refused("build 380", "build 0380", "bad build");
  check_edit_refused("build 380", "build -380", "bad build");
  check_edit_refused("build 380", "build 38O", "bad build");
  check_edit_refused("build 380", "build 4294967296", "bad build");
  check_edit_refused("build 380", "build  380", "bad build value");
  check_edit_refused("size 5000", "size 05000", "bad size");
  check_edit_refused("size 5000", "size 0", "bad size");
  check_edit_refused("size 5000", "size 5000x", "bad size");
  check_edit_refused("size 5000", "size -5000", "bad size");
  check_edit_refused("size 5000", "size 4294967296", "bad size");
  check_edit_refused("size 5000", "size  5000", "bad size value");
  check_edit_refused("size 5000", "size 5000 ", "bad size value");
  check_edit_refused("size 5000", "size ", "bad size value");
  check_edit_refused("sha256 1b5c", "sha256 1B5C", "sha256 is not 64");
  check_edit_refused("5b10\n", "5b1\n", "sha256 is not 64");
  check_edit_refused("5b10\n", "5b100\n", "sha256 is not 64");
  check_edit_refused("url https://", "url http://", "not https://host/path");
  check_edit_refused("url https://update.example.org/sancho", "url https://",
                     "not https://host/path");
  check_edit_refused(
    "update.example.org/sancho/release/"
    "sancho-1.0.0-alpha2.bin",
    "update.example.org/", "not https://host/path");
  check_edit_refused("update.example.org", "update_example.org",
                     "not https://host/path");
  check_edit_refused("example.org/", "example.org/ ", "not https://host/path");
  check_edit_refused("example.org/", "example.org/\"", "not https://host/path");
  check_edit_refused("example.org/", "example.org/\\", "not https://host/path");
  check_edit_refused("update prompt", "update\tprompt",
                     "changelog is not UTF-8");
  check_edit_refused("update prompt", "update \xc3\x28 prompt",
                     "changelog is not UTF-8");
  check_edit_refused("update prompt", "update \xc0\xaf prompt",
                     "changelog is not UTF-8");
  check_edit_refused("update prompt", "update \xed\xa0\x80 prompt",
                     "changelog is not UTF-8");
  check_edit_refused("update prompt", "update \xc2\x85 prompt",
                     "changelog is not UTF-8");
  check_edit_refused("update prompt", "update \xf4\x90\x80\x80 prompt",
                     "changelog is not UTF-8");
  check_edit_refused("update prompt", "update prompt \xe2\x82",
                     "changelog is not UTF-8");
  check_edit_refused("update prompt\n", "update prompt \n",
                     "bad changelog value");
  check_edit_refused("changelog quixote: update prompt\n", "changelog \n",
                     "bad changelog value");
  check_edit_refused("sig c08a", "sig C08A", "sig is not 128");
  check_edit_refused("sig c08a", "sig c08", "sig is not 128");
  check_edit_refused("b094a1\n", "b094a1\nsize 5000\n",
                     "line 11: nothing may follow sig");
  check_edit_refused("sig c08a", "signature c08a", "expected \"changelog\"");
}

static void test_parse_refuses_a_changelog_line_too_long(void) {
  char line[SC_UPDATE_CHANGELOG_LINE_MAX + 32];
  memset(line, 'x', sizeof line);
  memcpy(line, "changelog ", 10);
  line[10 + SC_UPDATE_CHANGELOG_LINE_MAX] = '\n';
  line[10 + SC_UPDATE_CHANGELOG_LINE_MAX + 1] = 0;
  check_edit_refused("changelog quixote: update prompt\n", line,
                     "changelog line too long");
}

static void test_parse_refuses_21_lines_past_changelog_25_past_manifest(void) {
  char text[TEXT_MAX];
  char lines[TEXT_MAX];
  lines[0] = 0;
  for(uint32_t i = 0; i < 25; i++) {
    char one[170];
    memset(one, 'y', sizeof one);
    memcpy(one, "changelog ", 10);
    one[160] = '\n';
    one[161] = 0;
    strcat(lines, one);
    if(i == 20) {
      check_edit_refused("changelog quixote: update prompt\n", lines,
                         "changelog too long");
    }
  }
  uint32_t length = edit("changelog quixote: update prompt\n", lines, text);
  CHECK(length > SC_UPDATE_MANIFEST_MAX);
  check_refused(text, length, "not 1..4096");
}

static psa_key_id_t make_key(uint8_t public_key[SC_UPDATE_PUBLIC_KEY_BYTES]) {
  psa_key_attributes_t attributes = psa_key_attributes_init();
  psa_set_key_type(&attributes,
                   PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_K1));
  psa_set_key_bits(&attributes, 256);
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_HASH);
  psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  psa_key_id_t key = 0;
  size_t length = 0;
  CHECK(psa_generate_key(&attributes, &key) == PSA_SUCCESS);
  CHECK(psa_export_public_key(key, public_key, SC_UPDATE_PUBLIC_KEY_BYTES,
                              &length) == PSA_SUCCESS);
  CHECK(length == SC_UPDATE_PUBLIC_KEY_BYTES && public_key[0] == 0x04);
  return key;
}

static uint32_t sign_manifest_with_version(psa_key_id_t key,
                                           const char* version,
                                           char out[TEXT_MAX]) {
  static const char HEX[] = "0123456789abcdef";
  char edited[TEXT_MAX];
  edit("1.0.0-alpha2\n", version, edited);
  const char* sig = strstr(edited, "sig ");
  CHECK(sig != NULL);
  uint32_t signed_bytes = (uint32_t)(sig - edited);
  uint8_t digest[SC_SHA256_BYTES];
  uint8_t signature[SC_UPDATE_SIGNATURE_BYTES];
  size_t signature_length = 0;
  hash_bytes((const uint8_t*)edited, signed_bytes, digest);
  CHECK(psa_sign_hash(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), digest,
                      sizeof digest, signature, sizeof signature,
                      &signature_length) == PSA_SUCCESS);
  CHECK(signature_length == SC_UPDATE_SIGNATURE_BYTES);
  memcpy(out, edited, signed_bytes);
  memcpy(out + signed_bytes, "sig ", 4);
  for(uint32_t i = 0; i < SC_UPDATE_SIGNATURE_BYTES; i++) {
    out[signed_bytes + 4 + 2 * i] = HEX[signature[i] >> 4];
    out[signed_bytes + 4 + 2 * i + 1] = HEX[signature[i] & 15];
  }
  uint32_t length = signed_bytes + 4 + 2 * SC_UPDATE_SIGNATURE_BYTES;
  out[length++] = '\n';
  out[length] = 0;
  return length;
}

static int32_t parse_then_check_signature(const char* text, uint32_t length,
                                          const uint8_t* public_key) {
  ft_err error = {""};
  CHECK(sc_update_parse_manifest(text, length, &g_manifest, &error) == 0);
  return sc_update_check_signature(text, &g_manifest, &g_psa.sha256,
                                   sc_update_psa_verify, NULL, public_key,
                                   &error);
}

static void test_release_py_signature_checks(void) {
  CHECK(parse_then_check_signature(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1,
          PUBLIC_KEY) == 0);
}

static void test_signed_field_changed_fails_the_signature(void) {
  char text[TEXT_MAX];
  uint32_t length = edit("1.0.0-alpha2\n", "1.0.0-alpha3\n", text);
  CHECK(parse_then_check_signature(text, length, PUBLIC_KEY) == -1);
  length = edit("build 380", "build 381", text);
  CHECK(parse_then_check_signature(text, length, PUBLIC_KEY) == -1);
  length = edit("size 5000", "size 5001", text);
  CHECK(parse_then_check_signature(text, length, PUBLIC_KEY) == -1);
  length = edit("update prompt", "update promp7", text);
  CHECK(parse_then_check_signature(text, length, PUBLIC_KEY) == -1);
}

static void test_one_digit_of_r_or_s_changed_fails_the_signature(void) {
  char text[TEXT_MAX];
  uint32_t length = edit("sig c08a", "sig c08b", text);
  CHECK(parse_then_check_signature(text, length, PUBLIC_KEY) == -1);
  length = edit("b094a1\n", "b094a0\n", text);
  CHECK(parse_then_check_signature(text, length, PUBLIC_KEY) == -1);
}

static void test_key_not_on_the_curve_fails(void) {
  uint8_t broken_key[SC_UPDATE_PUBLIC_KEY_BYTES];
  memcpy(broken_key, PUBLIC_KEY, sizeof broken_key);
  broken_key[64] ^= 1;
  CHECK(parse_then_check_signature(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1,
          broken_key) == -1);
}

static void test_each_key_checks_only_its_own_manifests(void) {
  char text[TEXT_MAX];
  uint8_t test_key[SC_UPDATE_PUBLIC_KEY_BYTES];
  psa_key_id_t key = make_key(test_key);
  uint32_t length = sign_manifest_with_version(key, "1.0.0-alpha9\n", text);
  CHECK(parse_then_check_signature(text, length, test_key) == 0);
  CHECK(strcmp(g_manifest.version, "1.0.0-alpha9") == 0);
  CHECK(parse_then_check_signature(text, length, PUBLIC_KEY) == -1);
  CHECK(parse_then_check_signature(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1,
          test_key) == -1);
  psa_destroy_key(key);
}

static uint8_t g_image[IMAGE_MAX];

static int32_t write_image_in_awkward_chunks(const sc_flash* slot,
                                             uint32_t image_bytes,
                                             uint32_t sent_bytes,
                                             const uint8_t* sha256_or_null) {
  static const uint32_t CHUNKS[] = {1, 7, 255, 256, 257, 4095, 4096, 5000};
  uint8_t digest[SC_SHA256_BYTES];
  sc_slot_writer writer;
  ft_err error = {""};
  make_image(g_image, image_bytes > sent_bytes ? image_bytes : sent_bytes);
  hash_bytes(g_image, image_bytes, digest);
  if(sha256_or_null != NULL) memcpy(digest, sha256_or_null, sizeof digest);
  if(sc_slot_start(&writer, slot, &g_psa.sha256, image_bytes, digest, &error) !=
     0) {
    return -1;
  }
  uint32_t sent = 0;
  for(uint32_t round = 0; sent < sent_bytes; round++) {
    uint32_t chunk = CHUNKS[round % (sizeof CHUNKS / sizeof CHUNKS[0])];
    if(chunk > sent_bytes - sent) chunk = sent_bytes - sent;
    if(sc_slot_add(&writer, g_image + sent, chunk, &error) != 0) {
      CHECK(error.message[0] != 0);
      bool is_more_refused_once_ended =
        sc_slot_add(&writer, g_image, 1, &error) == -1;
      CHECK(is_more_refused_once_ended);
      return -1;
    }
    sent += chunk;
  }
  if(sc_slot_finish(&writer, &error) != 0) return -1;
  sc_slot_progress progress;
  uint32_t small_read_back_step = 1000;
  while((progress = sc_slot_read_back(&writer, small_read_back_step, &error)) ==
        SC_SLOT_MORE) {
  }
  if(progress == SC_SLOT_FAILED) {
    CHECK(error.message[0] != 0);
    return -1;
  }
  CHECK(writer.read_back_bytes == image_bytes);
  return 0;
}

static void check_image_then_erased_to_sector_end_rest_untouched(
  uint32_t image_bytes) {
  uint32_t pages_end = (image_bytes + PAGE_BYTES - 1) / PAGE_BYTES * PAGE_BYTES;
  uint32_t sectors_end =
    (image_bytes + SECTOR_BYTES - 1) / SECTOR_BYTES * SECTOR_BYTES;
  CHECK(g_fake.is_flash_rule_broken == false);
  CHECK(memcmp(g_fake.bytes, g_image, image_bytes) == 0);
  for(uint32_t i = image_bytes; i < REGION_BYTES; i++) {
    CHECK(g_fake.bytes[i] == (i < sectors_end ? 0xFF : UNTOUCHED_BYTE));
  }
  CHECK(g_fake.erases == sectors_end / SECTOR_BYTES);
  CHECK(g_fake.programs == pages_end / PAGE_BYTES);
}

static void test_writer_good(void) {
  static const uint32_t SIZES[] = {
    1, 255, 256, 257, 4096, 4097, 5000, REGION_BYTES - 1, REGION_BYTES};
  for(uint32_t i = 0; i < sizeof SIZES / sizeof SIZES[0]; i++) {
    sc_flash slot = make_untouched_region();
    CHECK(write_image_in_awkward_chunks(&slot, SIZES[i], SIZES[i], NULL) == 0);
    check_image_then_erased_to_sector_end_rest_untouched(SIZES[i]);
  }
}

static void test_writer_refuses_too_big_or_empty_before_any_flash_call(void) {
  sc_slot_writer writer;
  ft_err error = {""};
  uint8_t digest[SC_SHA256_BYTES] = {0};
  sc_flash slot = make_untouched_region();
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, REGION_BYTES + 1, digest,
                      &error) == -1);
  CHECK(strstr(error.message, "bigger than the slot") != NULL);
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 0, digest, &error) == -1);
  CHECK(g_fake.reads + g_fake.erases + g_fake.programs == 0);
}

static void test_writer_refuses_geometry_it_does_not_handle(void) {
  sc_slot_writer writer;
  ft_err error = {""};
  uint8_t digest[SC_SHA256_BYTES] = {0};
  sc_flash slot = make_untouched_region();
  slot.page_bytes = 2 * SC_SLOT_PAGE_MAX;
  slot.sector_bytes = 4 * SC_SLOT_PAGE_MAX;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
  slot = make_untouched_region();
  slot.sector_bytes = 1000;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
  slot = make_untouched_region();
  slot.sector_multiple_region_bytes = REGION_BYTES - PAGE_BYTES;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
  slot = make_untouched_region();
  slot.erase = NULL;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
}

static void test_writer_never_started_takes_nothing_and_abort_is_harmless(
  void) {
  sc_slot_writer writer;
  ft_err error = {""};
  uint8_t digest[SC_SHA256_BYTES] = {0};
  memset(&writer, 0, sizeof writer);
  CHECK(sc_slot_add(&writer, digest, 1, &error) == -1);
  CHECK(sc_slot_finish(&writer, &error) == -1);
  CHECK(sc_slot_read_back(&writer, 1, &error) == SC_SLOT_FAILED);
  sc_slot_abort(&writer);
}

static void test_writer_abort_part_way_erases_what_was_written(void) {
  sc_slot_writer writer;
  ft_err error = {""};
  uint8_t digest[SC_SHA256_BYTES] = {0};
  sc_flash slot = make_untouched_region();
  make_image(g_image, 5000);
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 5000, digest, &error) ==
        0);
  CHECK(sc_slot_add(&writer, g_image, 4500, &error) == 0);
  sc_slot_abort(&writer);
  check_erased_up_to(2 * SECTOR_BYTES);
  CHECK(sc_slot_add(&writer, g_image, 1, &error) == -1);
}

static void test_writer_one_byte_too_many_in_the_chunk_crossing_the_end(void) {
  sc_flash slot = make_untouched_region();
  CHECK(write_image_in_awkward_chunks(&slot, 5000, 5001, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_writer_far_too_many_refused_at_first_chunk_past_end(void) {
  sc_flash slot = make_untouched_region();
  CHECK(write_image_in_awkward_chunks(&slot, 300, 9000, NULL) == -1);
  check_erased_up_to(SECTOR_BYTES);
}

static void test_writer_too_few_or_no_bytes(void) {
  sc_flash slot = make_untouched_region();
  CHECK(write_image_in_awkward_chunks(&slot, 5000, 4999, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
  slot = make_untouched_region();
  CHECK(write_image_in_awkward_chunks(&slot, 5000, 0, NULL) == -1);
  check_erased_up_to(0);
}

static void test_writer_bytes_other_than_the_manifest_names(void) {
  uint8_t wrong[SC_SHA256_BYTES];
  sc_flash slot = make_untouched_region();
  memset(wrong, 0x42, sizeof wrong);
  CHECK(write_image_in_awkward_chunks(&slot, 5000, 5000, wrong) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_writer_failing_second_sector_erase_erases_both_again(void) {
  sc_flash slot = make_untouched_region();
  g_fake.erase_call_that_fails = 2;
  CHECK(write_image_in_awkward_chunks(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_writer_failing_first_erase(void) {
  sc_flash slot = make_untouched_region();
  g_fake.erase_call_that_fails = 1;
  CHECK(write_image_in_awkward_chunks(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(SECTOR_BYTES);
}

static void test_writer_failing_program_in_the_second_sector(void) {
  sc_flash slot = make_untouched_region();
  g_fake.program_call_that_fails = 20;
  CHECK(write_image_in_awkward_chunks(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_writer_failing_last_part_page_program_in_finish(void) {
  sc_flash slot = make_untouched_region();
  g_fake.program_call_that_fails = 20;
  CHECK(write_image_in_awkward_chunks(&slot, 4900, 4900, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_writer_failing_read_while_reading_back(void) {
  sc_flash slot = make_untouched_region();
  g_fake.read_call_that_fails = 7;
  CHECK(write_image_in_awkward_chunks(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(3 * SECTOR_BYTES);
}

static void test_writer_read_back_finds_a_lying_program(void) {
  sc_flash slot = make_untouched_region();
  g_fake.program_call_that_lies = 3;
  CHECK(write_image_in_awkward_chunks(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(3 * SECTOR_BYTES);
}

static void test_writer_reads_back_in_the_page_bytes_so_needs_no_more_ram(
  void) {
  sc_slot_writer writer;
  CHECK(sizeof writer.bytes_of_the_phase == SC_SLOT_PAGE_MAX);
  CHECK(sizeof writer.bytes_of_the_phase.piece_being_read_back ==
        sizeof writer.bytes_of_the_phase.page_being_written);
}

static bool g_is_task_queued_running_or_waiting;

static bool is_busy(void* context) {
  (void)context;
  return g_is_task_queued_running_or_waiting;
}

static sc_flash g_slot;
static sc_update g_update;
static uint32_t g_changes_told;

static void count_change(void* context) {
  (void)context;
  g_changes_told++;
}

static void start_update_on_untouched_region_idle_gate_open(
  const char* running_version, uint32_t running_build,
  sc_update_channel boot_channel) {
  sc_update_config config;
  g_slot = make_untouched_region();
  config.running_version = running_version;
  config.running_build = running_build;
  config.compiled_in_public_key = PUBLIC_KEY;
  config.sha256 = &g_psa.sha256;
  config.verify = sc_update_psa_verify;
  config.verify_context = NULL;
  config.slot = &g_slot;
  config.is_busy = is_busy;
  config.busy_context = NULL;
  config.on_status_changed_or_null = count_change;
  config.status_changed_context = NULL;
  g_is_task_queued_running_or_waiting = false;
  g_changes_told = 0;
  sc_update_init(&g_update, &config, boot_channel);
}

static void check_status_is_exactly(const char* expected) {
  static char json[SC_UPDATE_STATUS_MAX];
  int32_t length = sc_update_write_status(&g_update, json, sizeof json);
  CHECK(length > 0 && (size_t)length == strlen(json));
  if(strcmp(json, expected) != 0) {
    fprintf(stderr, "status\n  %s\nnot\n  %s\n", json, expected);
    CHECK(false);
  }
}

static int32_t check_with(const char* text, uint32_t length) {
  ft_err error = {""};
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  CHECK(g_update.state == SC_UPDATE_CHECKING);
  return sc_update_take_manifest(&g_update, text, length);
}

static void test_update_install(void) {
  ft_err error = {""};
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":null,\"state\":\"idle\",\"progress\":0,"
    "\"error\":null}");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NONE);
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":null,\"state\":\"checking\",\"progress\":0,"
    "\"error\":null}");
}

static void test_one_check_at_a_time_no_channel_change_or_install_meanwhile(
  void) {
  ft_err error = {""};
  CHECK(sc_update_begin_check(&g_update, &error) == -1);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == -1);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(sc_update_take_manifest(
          &g_update, RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":{\"version\":\"1.0.0-alpha2\",\"build\":380,"
    "\"size\":5000,"
    "\"changelog\":\"quixote: update prompt\\nlibft: 4800 ppi "
    "\xc2\xb7 6300 ppi\"},\"state\":\"idle\",\"progress\":0,"
    "\"error\":null}");
}

static void test_idle_gate_starts_nothing_changes_nothing(void) {
  ft_err error = {""};
  g_is_task_queued_running_or_waiting = true;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_BUSY);
  CHECK(g_update.state == SC_UPDATE_IDLE && g_fake.erases == 0);
  g_is_task_queued_running_or_waiting = false;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
  CHECK(g_update.state == SC_UPDATE_DOWNLOADING);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(sc_update_begin_check(&g_update, &error) == -1);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == -1);
  make_image(g_image, IMAGE_BYTES);
  CHECK(sc_update_add(&g_update, g_image, 3000) == 0);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":{\"version\":\"1.0.0-alpha2\",\"build\":380,"
    "\"size\":5000,"
    "\"changelog\":\"quixote: update prompt\\nlibft: 4800 ppi "
    "\xc2\xb7 6300 ppi\"},\"state\":\"downloading\","
    "\"progress\":3000,\"error\":null}");
  CHECK(sc_update_add(&g_update, g_image + 3000, IMAGE_BYTES - 3000) == 0);
  CHECK(sc_update_may_restart(&g_update) == false);
  CHECK(sc_update_finish(&g_update) == 0);
  CHECK(g_update.state == SC_UPDATE_VERIFYING);
  CHECK(sc_update_add(&g_update, g_image, 1) == -1);
  CHECK(g_update.state == SC_UPDATE_VERIFYING);
  CHECK(sc_update_verify_step(&g_update) == SC_UPDATE_READY);
  CHECK(memcmp(g_fake.bytes, g_image, IMAGE_BYTES) == 0);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":{\"version\":\"1.0.0-alpha2\",\"build\":380,"
    "\"size\":5000,"
    "\"changelog\":\"quixote: update prompt\\nlibft: 4800 ppi "
    "\xc2\xb7 6300 ppi\"},\"state\":\"ready\","
    "\"progress\":5000,\"error\":null}");
}

static void test_ready_waits_for_the_idle_gate_and_nothing_else_starts(void) {
  ft_err error = {""};
  g_is_task_queued_running_or_waiting = true;
  CHECK(sc_update_may_restart(&g_update) == false);
  g_is_task_queued_running_or_waiting = false;
  CHECK(sc_update_may_restart(&g_update));
  CHECK(sc_update_begin_check(&g_update, &error) == -1);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(g_fake.is_flash_rule_broken == false);
}

static void test_status_into_too_small_a_buffer_is_minus_1_never_past_it(void) {
  char small[40];
  CHECK(sc_update_write_status(&g_update, small, sizeof small) == -1);
  CHECK(strlen(small) < sizeof small);
}

static void test_running_version_has_nothing_to_offer(void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha2", MANIFEST_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available == false);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NONE);
}

static void test_another_channels_manifest_fails_the_check(void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_MAIN);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == -1);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":\"main\","
    "\"available\":null,\"state\":\"failed\",\"progress\":0,"
    "\"error\":\"the manifest is for channel release, not "
    "main\"}");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
}

static void test_switched_back_the_next_check_offers_it(void) {
  ft_err error = {""};
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(g_update.state == SC_UPDATE_IDLE);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available);
}

static void test_channel_switch_forgets_the_offer_until_checked(void) {
  ft_err error = {""};
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == 0);
  CHECK(g_update.has_available == false);
}

static void test_bad_manifest_error_has_its_quotes_escaped(void) {
  char text[TEXT_MAX];
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  uint32_t length = edit("version 1.0.0-alpha2\nbuild 380\n",
                         "build 380\nversion 1.0.0-alpha2\n", text);
  CHECK(check_with(text, length) == -1);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":null,\"state\":\"failed\",\"progress\":0,"
    "\"error\":\"manifest line 2: expected \\\"version\\\"\"}");
}

static void test_manifest_not_signed_by_the_compiled_in_key_fails(void) {
  char text[TEXT_MAX];
  uint32_t length = edit("size 5000", "size 5001", text);
  CHECK(check_with(text, length) == -1);
  CHECK(strstr(g_update.error.message, "signature") != NULL);
}

static void test_good_check_after_a_failed_one_clears_the_failure(void) {
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available && g_update.error.message[0] == 0);
}

static void test_failed_check_forgets_an_earlier_offer(void) {
  ft_err error = {""};
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  sc_update_fail_check(&g_update, "no network");
  CHECK(g_update.state == SC_UPDATE_FAILED);
  CHECK(g_update.has_available == false);
  CHECK(strcmp(g_update.error.message, "no network") == 0);
}

static void test_fail_check_and_take_manifest_only_while_checking(void) {
  sc_update_fail_check(&g_update, "late");
  CHECK(strcmp(g_update.error.message, "no network") == 0);
  CHECK(sc_update_take_manifest(
          &g_update, RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
}

static void test_image_bigger_than_the_slot_refused_at_the_check(void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  g_slot.sector_multiple_region_bytes = SECTOR_BYTES;
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == -1);
  CHECK(strstr(g_update.error.message, "does not fit the slot") != NULL);
}

static void test_higher_build_than_running_is_offered(void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available);
}

static void test_same_build_under_another_version_is_not_offered(void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", MANIFEST_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available == false);
}

static void test_older_build_on_the_boot_channel_is_never_offered(void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha3", RUNNING_NEWER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available == false);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NONE);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha3\",\"current_build\":400,"
    "\"channel\":\"release\",\"available\":null,\"state\":\"idle\","
    "\"progress\":0,\"error\":null}");
}

static void test_switched_from_main_to_release_offers_the_older_build(void) {
  ft_err error = {""};
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha3", RUNNING_NEWER_BUILD, SC_UPDATE_CHANNEL_MAIN);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha3\",\"current_build\":400,"
    "\"channel\":\"release\",\"available\":{\"version\":"
    "\"1.0.0-alpha2\",\"build\":380,\"size\":5000,\"changelog\":"
    "\"quixote: update prompt\\nlibft: 4800 ppi \xc2\xb7 6300 ppi\"},"
    "\"state\":\"idle\",\"progress\":0,\"error\":null}");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
}

static void test_switched_but_the_version_running_has_nothing_to_install(void) {
  ft_err error = {""};
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha2", MANIFEST_BUILD, SC_UPDATE_CHANNEL_MAIN);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available == false);
}

static void test_back_on_the_boot_channel_the_older_build_is_not_offered(void) {
  ft_err error = {""};
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha3", RUNNING_NEWER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == 0);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available == false);
}

static void test_same_channel_picked_again_is_no_switch(void) {
  ft_err error = {""};
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha3", RUNNING_NEWER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(g_update.has_available == false);
}

static void start_checked_install_with_g_image(void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
  make_image(g_image, IMAGE_BYTES);
}

static void test_broken_download_erases_the_slot_and_fails_with_reason(void) {
  start_checked_install_with_g_image();
  CHECK(sc_update_add(&g_update, g_image, 4500) == 0);
  sc_update_fail_download(&g_update, "the connection closed");
  CHECK(g_update.state == SC_UPDATE_FAILED);
  CHECK(strcmp(g_update.error.message, "the connection closed") == 0);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_download_too_many_bytes_fails(void) {
  start_checked_install_with_g_image();
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_add(&g_update, g_image, 1) == -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_download_other_bytes_than_the_signed_image_fails(void) {
  start_checked_install_with_g_image();
  g_image[1234] ^= 1;
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_finish(&g_update) == -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
  CHECK(strstr(g_update.error.message, "SHA-256") != NULL);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_download_short_fails(void) {
  start_checked_install_with_g_image();
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES - 1) == 0);
  CHECK(sc_update_finish(&g_update) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_lying_flash_right_stream_fails_the_read_back(void) {
  start_checked_install_with_g_image();
  g_fake.program_call_that_lies = 2;
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_finish(&g_update) == 0);
  CHECK(sc_update_verify_step(&g_update) == SC_UPDATE_FAILED);
  CHECK(strstr(g_update.error.message, "read back") != NULL);
  check_erased_up_to(2 * SECTOR_BYTES);
  check_status_is_exactly(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":{\"version\":\"1.0.0-alpha2\",\"build\":380,"
    "\"size\":5000,"
    "\"changelog\":\"quixote: update prompt\\nlibft: 4800 ppi "
    "\xc2\xb7 6300 ppi\"},\"state\":\"failed\",\"progress\":0,"
    "\"error\":\"the slot does not read back as the image\"}");
}

static void test_failing_first_erase_fails_and_leaves_nothing(void) {
  start_checked_install_with_g_image();
  g_fake.erase_call_that_fails = 1;
  CHECK(sc_update_add(&g_update, g_image, 300) == -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
  check_erased_up_to(SECTOR_BYTES);
}

static void test_after_a_failure_a_new_check_lets_install_work_again(void) {
  start_checked_install_with_g_image();
  sc_update_fail_download(&g_update, "gone");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(check_with(
          RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_finish(&g_update) == 0);
  CHECK(sc_update_verify_step(&g_update) == SC_UPDATE_READY);
}

static void test_init_is_told_as_a_change_to_a_stream_open_across_a_restart(
  void) {
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(g_changes_told == 1);
}

static void test_each_change_of_the_get_answer_is_told_once_a_refusal_never(
  void) {
  ft_err error = {""};
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(g_changes_told == 1);
  CHECK(sc_update_begin_check(&g_update, &error) == 0 && g_changes_told == 2);
  CHECK(sc_update_begin_check(&g_update, &error) == -1 && g_changes_told == 2);
  CHECK(sc_update_take_manifest(
          &g_update, RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY,
          sizeof RELEASE_PY_MANIFEST_SIGNED_WITH_A_DESTROYED_KEY - 1) == 0 &&
        g_changes_told == 3);
  g_is_task_queued_running_or_waiting = true;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_BUSY &&
        g_changes_told == 3);
  g_is_task_queued_running_or_waiting = false;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED &&
        g_changes_told == 4);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) ==
          -1 &&
        g_changes_told == 4);
}

static void test_progress_is_told_at_each_whole_percent(void) {
  enum { ONE_PERCENT_OF_IMAGE_BYTES = IMAGE_BYTES / 100 };
  start_checked_install_with_g_image();
  g_changes_told = 0;
  CHECK(sc_update_add(&g_update, g_image, ONE_PERCENT_OF_IMAGE_BYTES - 1) ==
          0 &&
        g_changes_told == 0);
  CHECK(sc_update_add(&g_update, g_image + ONE_PERCENT_OF_IMAGE_BYTES - 1, 1) ==
          0 &&
        g_changes_told == 1);
  CHECK(sc_update_add(&g_update, g_image + ONE_PERCENT_OF_IMAGE_BYTES, 10) ==
          0 &&
        g_changes_told == 1);
  CHECK(sc_update_add(&g_update, g_image + ONE_PERCENT_OF_IMAGE_BYTES + 10,
                      IMAGE_BYTES - ONE_PERCENT_OF_IMAGE_BYTES - 10) == 0 &&
        g_changes_told == 2);
  CHECK(sc_update_finish(&g_update) == 0 && g_changes_told == 3);
  CHECK(sc_update_verify_step(&g_update) == SC_UPDATE_READY &&
        g_changes_told == 4);
}

static void test_a_failed_check_is_told_and_so_is_a_channel_change(void) {
  ft_err error = {""};
  start_update_on_untouched_region_idle_gate_open(
    "1.0.0-alpha1", RUNNING_OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  sc_update_fail_check(&g_update, "no network");
  CHECK(g_update.state == SC_UPDATE_FAILED && g_changes_told == 3);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == 0 &&
        g_changes_told == 4);
}

static void test_psa_start_drops_an_unfinished_digest(void) {
  static const uint8_t SHA256_OF_ABC[SC_SHA256_BYTES] = {
    0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
    0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
    0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
  const sc_sha256* sha256 = &g_psa.sha256;
  uint8_t digest[SC_SHA256_BYTES];
  CHECK(sha256->start(sha256->context) == 0);
  CHECK(sha256->add(sha256->context, (const uint8_t*)"dropped", 7) == 0);
  CHECK(sha256->start(sha256->context) == 0);
  CHECK(sha256->add(sha256->context, (const uint8_t*)"abc", 3) == 0);
  CHECK(sha256->finish(sha256->context, digest) == 0);
  CHECK(memcmp(digest, SHA256_OF_ABC, sizeof digest) == 0);
}

int main(void) {
  CHECK(sc_update_psa_init(&g_psa) == 0);
  test_psa_start_drops_an_unfinished_digest();
  test_parse_good();
  test_parse_no_changelog_at_all();
  test_parse_the_largest_size_and_build();
  test_parse_refused();
  test_parse_refuses_a_nul_inside_a_value();
  test_parse_refuses_bad_values();
  test_parse_refuses_a_changelog_line_too_long();
  test_parse_refuses_21_lines_past_changelog_25_past_manifest();
  test_release_py_signature_checks();
  test_signed_field_changed_fails_the_signature();
  test_one_digit_of_r_or_s_changed_fails_the_signature();
  test_key_not_on_the_curve_fails();
  test_each_key_checks_only_its_own_manifests();
  test_writer_good();
  test_writer_refuses_too_big_or_empty_before_any_flash_call();
  test_writer_refuses_geometry_it_does_not_handle();
  test_writer_never_started_takes_nothing_and_abort_is_harmless();
  test_writer_abort_part_way_erases_what_was_written();
  test_writer_one_byte_too_many_in_the_chunk_crossing_the_end();
  test_writer_far_too_many_refused_at_first_chunk_past_end();
  test_writer_too_few_or_no_bytes();
  test_writer_bytes_other_than_the_manifest_names();
  test_writer_failing_second_sector_erase_erases_both_again();
  test_writer_failing_first_erase();
  test_writer_failing_program_in_the_second_sector();
  test_writer_failing_last_part_page_program_in_finish();
  test_writer_failing_read_while_reading_back();
  test_writer_read_back_finds_a_lying_program();
  test_writer_reads_back_in_the_page_bytes_so_needs_no_more_ram();
  test_update_install();
  test_one_check_at_a_time_no_channel_change_or_install_meanwhile();
  test_idle_gate_starts_nothing_changes_nothing();
  test_ready_waits_for_the_idle_gate_and_nothing_else_starts();
  test_status_into_too_small_a_buffer_is_minus_1_never_past_it();
  test_running_version_has_nothing_to_offer();
  test_another_channels_manifest_fails_the_check();
  test_switched_back_the_next_check_offers_it();
  test_channel_switch_forgets_the_offer_until_checked();
  test_bad_manifest_error_has_its_quotes_escaped();
  test_manifest_not_signed_by_the_compiled_in_key_fails();
  test_good_check_after_a_failed_one_clears_the_failure();
  test_failed_check_forgets_an_earlier_offer();
  test_fail_check_and_take_manifest_only_while_checking();
  test_image_bigger_than_the_slot_refused_at_the_check();
  test_higher_build_than_running_is_offered();
  test_same_build_under_another_version_is_not_offered();
  test_older_build_on_the_boot_channel_is_never_offered();
  test_switched_from_main_to_release_offers_the_older_build();
  test_switched_but_the_version_running_has_nothing_to_install();
  test_back_on_the_boot_channel_the_older_build_is_not_offered();
  test_same_channel_picked_again_is_no_switch();
  test_broken_download_erases_the_slot_and_fails_with_reason();
  test_download_too_many_bytes_fails();
  test_download_other_bytes_than_the_signed_image_fails();
  test_download_short_fails();
  test_lying_flash_right_stream_fails_the_read_back();
  test_failing_first_erase_fails_and_leaves_nothing();
  test_after_a_failure_a_new_check_lets_install_work_again();
  test_init_is_told_as_a_change_to_a_stream_open_across_a_restart();
  test_each_change_of_the_get_answer_is_told_once_a_refusal_never();
  test_progress_is_told_at_each_whole_percent();
  test_a_failed_check_is_told_and_so_is_a_channel_change();
  return TEST_DONE();
}
