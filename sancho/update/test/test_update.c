/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_update and sc_slot: the manifest format (a good one, and every way
 * it is refused), its signature (a manifest tools/release/release.py
 * signed with a throwaway key, and a key made here at test time), the
 * slot writer on a fake flash (chunks of every size, too many and too
 * few bytes, a wrong SHA-256, failing and lying flash calls: what was
 * touched is erased, nothing else), and the update's states with the
 * idle gate, the order of builds (higher only on the channel it started
 * on, any other version after a switch) and the status JSON (pinned).
 * Crypto: mbedTLS's PSA (sc_update_psa.c). */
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

/* The manifest release.py wrote for IMAGE_BYTES of make_image (the
 * changelog from a file, one line with a UTF-8 middle dot), signed with
 * a key made for this once and thrown away: only its public half,
 * PUBLIC_KEY, is kept. */
static const char MANIFEST[] =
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
/* where its sig line starts: the signed bytes are the ones before */
#define MANIFEST_SIGNED_BYTES 286
static const uint8_t PUBLIC_KEY[SC_UPDATE_PUBLIC_KEY_BYTES] = {
  0x04, 0x45, 0x38, 0xa9, 0xf1, 0x80, 0x2f, 0x1a, 0x2c, 0xe6, 0xe8, 0xb0, 0x88,
  0xe3, 0x3c, 0x98, 0xe7, 0xf4, 0xe6, 0x3b, 0xac, 0x16, 0x66, 0x81, 0x60, 0x4b,
  0x17, 0x17, 0x3f, 0x0b, 0x0b, 0x76, 0xd2, 0xee, 0x64, 0x8a, 0x54, 0x5a, 0x47,
  0x42, 0xb9, 0x66, 0xbc, 0x2b, 0xf8, 0x6a, 0xd8, 0xbe, 0x03, 0x3e, 0x50, 0xe6,
  0xaa, 0xaf, 0x31, 0xd0, 0xe0, 0x50, 0xb3, 0x9c, 0x65, 0x7c, 0x9c, 0xe9, 0x2c};
#define IMAGE_BYTES 5000
/* its build, and the running ones the tests start from: older, newer */
#define MANIFEST_BUILD 380
#define OLDER_BUILD 372
#define NEWER_BUILD 400
#define CHANGELOG "quixote: update prompt\nlibft: 4800 ppi \xc2\xb7 6300 ppi"

/* the fake flash: the RP2350's units, a small region */
#define SECTOR_BYTES 4096
#define PAGE_BYTES 256
#define REGION_SECTORS 4
#define REGION_BYTES (REGION_SECTORS * SECTOR_BYTES)
/* what the region holds before a test: no write ever leaves this */
#define UNTOUCHED_BYTE 0xA5
/* the largest image a test writes, and the largest manifest it edits */
#define IMAGE_MAX REGION_BYTES
#define TEXT_MAX (2 * SC_UPDATE_MANIFEST_MAX)

static sc_update_psa g_psa;

/* make_image's bytes: the same rule release.py's input was made with */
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

/* A region of flash in RAM that checks sc_flash's rules and fails or
 * lies on the call a test names. */
typedef struct fake_flash {
  /* the region's bytes */
  uint8_t bytes[REGION_BYTES];
  /* calls so far */
  uint32_t reads, erases, programs;
  /* the call (1..) of its kind that fails, returning -1; 0: none */
  uint32_t failing_read, failing_erase, failing_program;
  /* the program call (1..) that says 0 but stores one bit wrong; 0:
   * none */
  uint32_t lying_program;
  /* a call broke the rules: out of the region, not aligned, or a
   * program onto bytes not erased */
  bool is_broken;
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
    fake->is_broken = true;
    return -1;
  }
  if(fake->reads == fake->failing_read) return -1;
  memcpy(out, fake->bytes + offset, length);
  return 0;
}

static int32_t fake_erase(void* ctx, uint32_t offset, uint32_t length) {
  fake_flash* fake = ctx;
  fake->erases++;
  if(is_inside(offset, length) == false ||
     offset % SECTOR_BYTES != 0 ||
     length % SECTOR_BYTES != 0) {
    fake->is_broken = true;
    return -1;
  }
  if(fake->erases == fake->failing_erase) return -1;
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
    fake->is_broken = true;
    return -1;
  }
  for(uint32_t i = 0; i < length; i++) {
    if(fake->bytes[offset + i] != 0xFF) fake->is_broken = true;
  }
  if(fake->programs == fake->failing_program) return -1;
  memcpy(fake->bytes + offset, data, length);
  /* flash programming only clears bits: the lie keeps one set */
  if(fake->programs == fake->lying_program) fake->bytes[offset + 3] ^= 0x10;
  return 0;
}

/* The fake as an sc_flash, its region UNTOUCHED_BYTE, no faults set. */
static sc_flash make_region(void) {
  memset(&g_fake, 0, sizeof g_fake);
  memset(g_fake.bytes, UNTOUCHED_BYTE, sizeof g_fake.bytes);
  sc_flash slot = {fake_read,    fake_erase,   fake_program, &g_fake,
                   REGION_BYTES, SECTOR_BYTES, PAGE_BYTES};
  return slot;
}

/* After a failed write that touched touched_bytes: those read erased,
 * the rest as before, no rule broken. */
static void check_erased_up_to(uint32_t touched_bytes) {
  CHECK(g_fake.is_broken == false);
  for(uint32_t i = 0; i < REGION_BYTES; i++) {
    uint8_t expected = i < touched_bytes ? 0xFF : UNTOUCHED_BYTE;
    if(g_fake.bytes[i] != expected) {
      fprintf(stderr, "byte %u is 0x%02x, not 0x%02x\n", (unsigned)i,
              g_fake.bytes[i], expected);
      CHECK(false);
    }
  }
}

/* MANIFEST with the first from replaced by to, into out (NUL-terminated).
 * Returns its length. */
static uint32_t edit(const char* from, const char* to, char out[TEXT_MAX]) {
  const char* at = strstr(MANIFEST, from);
  CHECK(at != NULL);
  size_t head = (size_t)(at - MANIFEST);
  size_t tail = strlen(at + strlen(from));
  CHECK(head + strlen(to) + tail < TEXT_MAX);
  memcpy(out, MANIFEST, head);
  memcpy(out + head, to, strlen(to));
  memcpy(out + head + strlen(to), at + strlen(from), tail + 1);
  /* safe: under TEXT_MAX, just checked */
  return (uint32_t)(head + strlen(to) + tail);
}

static sc_update_manifest g_manifest;

/* text must be refused; the message names what. */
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

/* MANIFEST with from replaced by to must be refused with message_part. */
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
  CHECK(sc_update_parse_manifest(MANIFEST, sizeof MANIFEST - 1, &g_manifest,
                                 &error) == 0);
  CHECK(strcmp(g_manifest.version, "1.0.0-alpha2") == 0);
  CHECK(g_manifest.build == MANIFEST_BUILD);
  CHECK(g_manifest.channel == SC_UPDATE_CHANNEL_RELEASE);
  CHECK(g_manifest.size_bytes == IMAGE_BYTES);
  CHECK(strcmp(g_manifest.url,
               "https://update.example.org/sancho/release/"
               "sancho-1.0.0-alpha2.bin") == 0);
  CHECK(strcmp(g_manifest.changelog, CHANGELOG) == 0);
  CHECK(g_manifest.signed_bytes == MANIFEST_SIGNED_BYTES);
  CHECK(memcmp(MANIFEST + MANIFEST_SIGNED_BYTES, "sig ", 4) == 0);
  CHECK(g_manifest.signature[0] == 0xc0 && g_manifest.signature[63] == 0xa1);
  make_image(image, IMAGE_BYTES);
  hash_bytes(image, IMAGE_BYTES, digest);
  CHECK(memcmp(digest, g_manifest.sha256, SC_SHA256_BYTES) == 0);
  /* no changelog at all is fine too */
  char text[TEXT_MAX];
  uint32_t length = edit(
    "changelog quixote: update prompt\n"
    "changelog libft: 4800 ppi \xc2\xb7 6300 ppi\n",
    "", text);
  CHECK(sc_update_parse_manifest(text, length, &g_manifest, &error) == 0);
  CHECK(g_manifest.changelog[0] == 0);
  /* the largest size there is */
  length = edit("size 5000\n", "size 4294967295\n", text);
  CHECK(sc_update_parse_manifest(text, length, &g_manifest, &error) == 0);
  CHECK(g_manifest.size_bytes == UINT32_MAX);
  /* the largest build there is */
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
  uint32_t length = sizeof MANIFEST - 1;
  check_refused(MANIFEST, 0, "0 bytes");
  check_refused(MANIFEST, length - 1, "no newline");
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
  /* a NUL inside a value */
  char text[TEXT_MAX];
  length = edit("1.0.0-alpha2\n", "1.0#0-alpha2\n", text);
  *strchr(text, '#') = 0;
  check_refused(text, length, "bad version");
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
  /* a changelog line too long, and the manifest too long */
  char line[SC_UPDATE_CHANGELOG_LINE_MAX + 32];
  memset(line, 'x', sizeof line);
  memcpy(line, "changelog ", 10);
  line[10 + SC_UPDATE_CHANGELOG_LINE_MAX] = '\n';
  line[10 + SC_UPDATE_CHANGELOG_LINE_MAX + 1] = 0;
  check_edit_refused("changelog quixote: update prompt\n", line,
                     "changelog line too long");
  /* 21 lines of 150 bytes: 3170 joined, past the changelog's limit,
   * the manifest under its own */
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
  /* 25 of them: past the manifest's 4096 bytes */
  length = edit("changelog quixote: update prompt\n", lines, text);
  CHECK(length > SC_UPDATE_MANIFEST_MAX);
  check_refused(text, length, "not 1..4096");
}

/* A key pair made now (PSA), its public half into public_key. */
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

/* MANIFEST's signed part (version edited to version) signed with key
 * into out: a whole manifest. Returns its length. */
static uint32_t sign_manifest(psa_key_id_t key, const char* version,
                              char out[TEXT_MAX]) {
  static const char HEX[] = "0123456789abcdef";
  char edited[TEXT_MAX];
  edit("1.0.0-alpha2\n", version, edited);
  const char* sig = strstr(edited, "sig ");
  CHECK(sig != NULL);
  /* safe: inside edited */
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

/* text parses; its signature checks with public_key or not */
static int32_t check_signed(const char* text, uint32_t length,
                            const uint8_t* public_key) {
  ft_err error = {""};
  CHECK(sc_update_parse_manifest(text, length, &g_manifest, &error) == 0);
  return sc_update_check_signature(text, &g_manifest, &g_psa.sha256,
                                   sc_update_psa_verify, NULL, public_key,
                                   &error);
}

static void test_signature(void) {
  char text[TEXT_MAX];
  uint32_t length = sizeof MANIFEST - 1;
  /* release.py's (openssl's) signature, checked here */
  CHECK(check_signed(MANIFEST, length, PUBLIC_KEY) == 0);
  /* a signed field changed: the version, the size, the changelog */
  length = edit("1.0.0-alpha2\n", "1.0.0-alpha3\n", text);
  CHECK(check_signed(text, length, PUBLIC_KEY) == -1);
  length = edit("build 380", "build 381", text);
  CHECK(check_signed(text, length, PUBLIC_KEY) == -1);
  length = edit("size 5000", "size 5001", text);
  CHECK(check_signed(text, length, PUBLIC_KEY) == -1);
  length = edit("update prompt", "update promp7", text);
  CHECK(check_signed(text, length, PUBLIC_KEY) == -1);
  /* the signature changed: one digit of r, one of s */
  length = edit("sig c08a", "sig c08b", text);
  CHECK(check_signed(text, length, PUBLIC_KEY) == -1);
  length = edit("b094a1\n", "b094a0\n", text);
  CHECK(check_signed(text, length, PUBLIC_KEY) == -1);
  /* a key that is not a point on the curve */
  uint8_t broken_key[SC_UPDATE_PUBLIC_KEY_BYTES];
  memcpy(broken_key, PUBLIC_KEY, sizeof broken_key);
  broken_key[64] ^= 1;
  CHECK(check_signed(MANIFEST, sizeof MANIFEST - 1, broken_key) == -1);
  /* a key made now: its own manifests check, the release key's do not,
   * and the release key does not check its manifests */
  uint8_t test_key[SC_UPDATE_PUBLIC_KEY_BYTES];
  psa_key_id_t key = make_key(test_key);
  length = sign_manifest(key, "1.0.0-alpha9\n", text);
  CHECK(check_signed(text, length, test_key) == 0);
  CHECK(strcmp(g_manifest.version, "1.0.0-alpha9") == 0);
  CHECK(check_signed(text, length, PUBLIC_KEY) == -1);
  CHECK(check_signed(MANIFEST, sizeof MANIFEST - 1, test_key) == -1);
  psa_destroy_key(key);
}

static uint8_t g_image[IMAGE_MAX];

/* sent_bytes of make_image written in chunks of every awkward size, as
 * an image of image_bytes (whose SHA-256 is sha256_override, or else
 * the right one); returns 0 when finished and read back, -1 when the
 * writer failed somewhere. */
static int32_t write_image(const sc_flash* slot, uint32_t image_bytes,
                           uint32_t sent_bytes,
                           const uint8_t* sha256_override) {
  static const uint32_t CHUNKS[] = {1, 7, 255, 256, 257, 4095, 4096, 5000};
  uint8_t digest[SC_SHA256_BYTES];
  sc_slot_writer writer;
  ft_err error = {""};
  make_image(g_image, image_bytes > sent_bytes ? image_bytes : sent_bytes);
  hash_bytes(g_image, image_bytes, digest);
  if(sha256_override != NULL) memcpy(digest, sha256_override, sizeof digest);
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
      /* ended: more is refused */
      CHECK(sc_slot_add(&writer, g_image, 1, &error) == -1);
      return -1;
    }
    sent += chunk;
  }
  if(sc_slot_finish(&writer, &error) != 0) return -1;
  sc_slot_progress progress;
  /* read back in small steps: several calls */
  while((progress = sc_slot_read_back(&writer, 1000, &error)) == SC_SLOT_MORE) {
  }
  if(progress == SC_SLOT_FAILED) {
    CHECK(error.message[0] != 0);
    return -1;
  }
  CHECK(writer.read_back_bytes == image_bytes);
  return 0;
}

/* After a good write of image_bytes: the image, 0xFF to its page's end,
 * every other byte untouched; one erase per sector used. */
static void check_written(uint32_t image_bytes) {
  uint32_t pages_end = (image_bytes + PAGE_BYTES - 1) / PAGE_BYTES * PAGE_BYTES;
  uint32_t sectors_end =
    (image_bytes + SECTOR_BYTES - 1) / SECTOR_BYTES * SECTOR_BYTES;
  CHECK(g_fake.is_broken == false);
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
    sc_flash slot = make_region();
    CHECK(write_image(&slot, SIZES[i], SIZES[i], NULL) == 0);
    check_written(SIZES[i]);
  }
}

static void test_writer_refused(void) {
  sc_slot_writer writer;
  ft_err error = {""};
  uint8_t digest[SC_SHA256_BYTES] = {0};
  /* too big, empty: refused before any flash call */
  sc_flash slot = make_region();
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, REGION_BYTES + 1, digest,
                      &error) == -1);
  CHECK(strstr(error.message, "bigger than the slot") != NULL);
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 0, digest, &error) == -1);
  CHECK(g_fake.reads + g_fake.erases + g_fake.programs == 0);
  /* geometry the writer does not handle */
  slot.page_bytes = 2 * SC_SLOT_PAGE_MAX;
  slot.sector_bytes = 4 * SC_SLOT_PAGE_MAX;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
  slot = make_region();
  slot.sector_bytes = 1000;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
  slot = make_region();
  slot.size = REGION_BYTES - PAGE_BYTES;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
  slot = make_region();
  slot.erase = NULL;
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 10, digest, &error) == -1);
  /* never started, or ended: nothing taken, abort harmless */
  memset(&writer, 0, sizeof writer);
  CHECK(sc_slot_add(&writer, digest, 1, &error) == -1);
  CHECK(sc_slot_finish(&writer, &error) == -1);
  CHECK(sc_slot_read_back(&writer, 1, &error) == SC_SLOT_FAILED);
  sc_slot_abort(&writer);
  /* abort part way: what was written is erased */
  slot = make_region();
  make_image(g_image, 5000);
  CHECK(sc_slot_start(&writer, &slot, &g_psa.sha256, 5000, digest, &error) ==
        0);
  CHECK(sc_slot_add(&writer, g_image, 4500, &error) == 0);
  sc_slot_abort(&writer);
  check_erased_up_to(2 * SECTOR_BYTES);
  CHECK(sc_slot_add(&writer, g_image, 1, &error) == -1);
}

static void test_writer_mismatch(void) {
  uint8_t wrong[SC_SHA256_BYTES];
  /* one byte too many, in the chunk that crosses the end */
  sc_flash slot = make_region();
  CHECK(write_image(&slot, 5000, 5001, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* far too many: refused at the first chunk past the end */
  slot = make_region();
  CHECK(write_image(&slot, 300, 9000, NULL) == -1);
  check_erased_up_to(SECTOR_BYTES);
  /* too few */
  slot = make_region();
  CHECK(write_image(&slot, 5000, 4999, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* nothing at all */
  slot = make_region();
  CHECK(write_image(&slot, 5000, 0, NULL) == -1);
  check_erased_up_to(0);
  /* the bytes are not the ones the manifest names */
  slot = make_region();
  memset(wrong, 0x42, sizeof wrong);
  CHECK(write_image(&slot, 5000, 5000, wrong) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
}

static void test_writer_faults(void) {
  /* the second sector's erase fails: both are erased again */
  sc_flash slot = make_region();
  g_fake.failing_erase = 2;
  CHECK(write_image(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* the first erase fails */
  slot = make_region();
  g_fake.failing_erase = 1;
  CHECK(write_image(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(SECTOR_BYTES);
  /* a program fails in the second sector */
  slot = make_region();
  g_fake.failing_program = 20;
  CHECK(write_image(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* the last part page's program fails (in finish) */
  slot = make_region();
  g_fake.failing_program = 20;
  CHECK(write_image(&slot, 4900, 4900, NULL) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* a read fails while reading back */
  slot = make_region();
  g_fake.failing_read = 7;
  CHECK(write_image(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(3 * SECTOR_BYTES);
  /* a program says it worked but one bit did not take: the read back
   * finds it */
  slot = make_region();
  g_fake.lying_program = 3;
  CHECK(write_image(&slot, 9000, 9000, NULL) == -1);
  check_erased_up_to(3 * SECTOR_BYTES);
}

/* the idle gate's answer (a task queued, running or waiting) */
static bool g_is_busy;

static bool is_busy(void* context) {
  (void)context;
  return g_is_busy;
}

static sc_flash g_slot;
static sc_update g_update;
/* the changes the update told (config.changed) */
static uint32_t g_changes;

static void count_change(void* context) {
  (void)context;
  g_changes++;
}

/* an update on a fresh fake region, running version and build,
 * following (and started on) channel, the idle gate open */
static void start_update(const char* version, uint32_t build,
                         sc_update_channel channel) {
  sc_update_config config;
  g_slot = make_region();
  config.current_version = version;
  config.current_build = build;
  config.public_key = PUBLIC_KEY;
  config.sha256 = &g_psa.sha256;
  config.verify = sc_update_psa_verify;
  config.verify_context = NULL;
  config.slot = &g_slot;
  config.is_busy = is_busy;
  config.busy_context = NULL;
  config.changed = count_change;
  config.changed_context = NULL;
  g_is_busy = false;
  g_changes = 0;
  sc_update_init(&g_update, &config, channel);
}

/* the status JSON must be exactly expected */
static void check_status(const char* expected) {
  static char json[SC_UPDATE_STATUS_MAX];
  int32_t length = sc_update_write_status(&g_update, json, sizeof json);
  CHECK(length > 0 && (size_t)length == strlen(json));
  if(strcmp(json, expected) != 0) {
    fprintf(stderr, "status\n  %s\nnot\n  %s\n", json, expected);
    CHECK(false);
  }
}

/* a check of text: 0 (idle after) or -1 (failed) */
static int32_t check_with(const char* text, uint32_t length) {
  ft_err error = {""};
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  CHECK(g_update.state == SC_UPDATE_CHECKING);
  return sc_update_take_manifest(&g_update, text, length);
}

static void test_update_install(void) {
  ft_err error = {""};
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  check_status(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":null,\"state\":\"idle\",\"progress\":0,"
    "\"error\":null}");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NONE);
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  check_status(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":null,\"state\":\"checking\",\"progress\":0,"
    "\"error\":null}");
  /* one check at a time; no channel change, no install meanwhile */
  CHECK(sc_update_begin_check(&g_update, &error) == -1);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == -1);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(sc_update_take_manifest(&g_update, MANIFEST, sizeof MANIFEST - 1) == 0);
  check_status(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":{\"version\":\"1.0.0-alpha2\",\"build\":380,"
    "\"size\":5000,"
    "\"changelog\":\"quixote: update prompt\\nlibft: 4800 ppi "
    "\xc2\xb7 6300 ppi\"},\"state\":\"idle\",\"progress\":0,"
    "\"error\":null}");
  /* the idle gate: nothing starts, nothing changes */
  g_is_busy = true;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_BUSY);
  CHECK(g_update.state == SC_UPDATE_IDLE && g_fake.erases == 0);
  g_is_busy = false;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
  CHECK(g_update.state == SC_UPDATE_DOWNLOADING);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(sc_update_begin_check(&g_update, &error) == -1);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == -1);
  make_image(g_image, IMAGE_BYTES);
  CHECK(sc_update_add(&g_update, g_image, 3000) == 0);
  check_status(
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
  check_status(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":{\"version\":\"1.0.0-alpha2\",\"build\":380,"
    "\"size\":5000,"
    "\"changelog\":\"quixote: update prompt\\nlibft: 4800 ppi "
    "\xc2\xb7 6300 ppi\"},\"state\":\"ready\","
    "\"progress\":5000,\"error\":null}");
  /* ready waits for the idle gate too; nothing else starts */
  g_is_busy = true;
  CHECK(sc_update_may_restart(&g_update) == false);
  g_is_busy = false;
  CHECK(sc_update_may_restart(&g_update));
  CHECK(sc_update_begin_check(&g_update, &error) == -1);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(g_fake.is_broken == false);
  /* too small a buffer: -1, never past it */
  char small[40];
  CHECK(sc_update_write_status(&g_update, small, sizeof small) == -1);
  CHECK(strlen(small) < sizeof small);
}

static void test_update_checks(void) {
  ft_err error = {""};
  char text[TEXT_MAX];
  uint32_t length;
  /* the running version: nothing to offer */
  start_update("1.0.0-alpha2", MANIFEST_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available == false);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NONE);
  /* another channel's manifest */
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_MAIN);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == -1);
  check_status(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":\"main\","
    "\"available\":null,\"state\":\"failed\",\"progress\":0,"
    "\"error\":\"the manifest is for channel release, not "
    "main\"}");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  /* switched back: the next check offers it */
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(g_update.state == SC_UPDATE_IDLE);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available);
  /* a channel switch forgets it until checked */
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == 0);
  CHECK(g_update.has_available == false);
  /* a bad manifest: its error, quotes escaped */
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  length = edit("version 1.0.0-alpha2\nbuild 380\n",
                "build 380\nversion 1.0.0-alpha2\n", text);
  CHECK(check_with(text, length) == -1);
  check_status(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":null,\"state\":\"failed\",\"progress\":0,"
    "\"error\":\"manifest line 2: expected \\\"version\\\"\"}");
  /* not signed by the compiled-in key */
  length = edit("size 5000", "size 5001", text);
  CHECK(check_with(text, length) == -1);
  CHECK(strstr(g_update.error.message, "signature") != NULL);
  /* a good check after a failed one clears the failure */
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available && g_update.error.message[0] == 0);
  /* a failed check forgets what an earlier one offered */
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  sc_update_fail_check(&g_update, "no network");
  CHECK(g_update.state == SC_UPDATE_FAILED);
  CHECK(g_update.has_available == false);
  CHECK(strcmp(g_update.error.message, "no network") == 0);
  /* only while checking */
  sc_update_fail_check(&g_update, "late");
  CHECK(strcmp(g_update.error.message, "no network") == 0);
  CHECK(sc_update_take_manifest(&g_update, MANIFEST, sizeof MANIFEST - 1) ==
        -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
  /* an image bigger than the slot is refused at the check */
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  g_slot.size = SECTOR_BYTES;
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == -1);
  CHECK(strstr(g_update.error.message, "does not fit the slot") != NULL);
}

/* Which build is offered: on the channel it started on only a higher
 * one; after the user's switch any other version, older too (the only
 * way down); back on the first channel, higher only again. */
static void test_update_order(void) {
  ft_err error = {""};
  /* a higher build than the running one: offered */
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available);
  /* the same build under another version: not newer, not offered */
  start_update("1.0.0-alpha1", MANIFEST_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available == false);
  /* an older build on the channel it started on: never by itself */
  start_update("1.0.0-alpha3", NEWER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available == false);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NONE);
  check_status(
    "{\"current\":\"1.0.0-alpha3\",\"current_build\":400,"
    "\"channel\":\"release\",\"available\":null,\"state\":\"idle\","
    "\"progress\":0,\"error\":null}");
  /* started on main, switched to release: the older build is offered,
   * its build below current_build (a downgrade) */
  start_update("1.0.0-alpha3", NEWER_BUILD, SC_UPDATE_CHANNEL_MAIN);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available);
  check_status(
    "{\"current\":\"1.0.0-alpha3\",\"current_build\":400,"
    "\"channel\":\"release\",\"available\":{\"version\":"
    "\"1.0.0-alpha2\",\"build\":380,\"size\":5000,\"changelog\":"
    "\"quixote: update prompt\\nlibft: 4800 ppi \xc2\xb7 6300 ppi\"},"
    "\"state\":\"idle\",\"progress\":0,\"error\":null}");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
  /* switched, but the version running: nothing to install */
  start_update("1.0.0-alpha2", MANIFEST_BUILD, SC_UPDATE_CHANNEL_MAIN);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available == false);
  /* release -> main -> release: back on the channel it started on, the
   * older build is not offered again */
  start_update("1.0.0-alpha3", NEWER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == 0);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available == false);
  /* the same channel picked again ("Check now") is no switch */
  start_update("1.0.0-alpha3", NEWER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_RELEASE, &error) ==
        0);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(g_update.has_available == false);
}

/* An update checked and its Install started; g_image is the image. */
static void start_install(void) {
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
  make_image(g_image, IMAGE_BYTES);
}

static void test_update_failures(void) {
  /* the download breaks: the slot erased, failed with the reason */
  start_install();
  CHECK(sc_update_add(&g_update, g_image, 4500) == 0);
  sc_update_fail_download(&g_update, "the connection closed");
  CHECK(g_update.state == SC_UPDATE_FAILED);
  CHECK(strcmp(g_update.error.message, "the connection closed") == 0);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* too many bytes */
  start_install();
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_add(&g_update, g_image, 1) == -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* other bytes than the signed image's */
  start_install();
  g_image[1234] ^= 1;
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_finish(&g_update) == -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
  CHECK(strstr(g_update.error.message, "SHA-256") != NULL);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* short */
  start_install();
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES - 1) == 0);
  CHECK(sc_update_finish(&g_update) == -1);
  check_erased_up_to(2 * SECTOR_BYTES);
  /* the flash lies: the stream was right, the read back is not */
  start_install();
  g_fake.lying_program = 2;
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_finish(&g_update) == 0);
  CHECK(sc_update_verify_step(&g_update) == SC_UPDATE_FAILED);
  CHECK(strstr(g_update.error.message, "read back") != NULL);
  check_erased_up_to(2 * SECTOR_BYTES);
  check_status(
    "{\"current\":\"1.0.0-alpha1\",\"current_build\":372,\"channel\":"
    "\"release\","
    "\"available\":{\"version\":\"1.0.0-alpha2\",\"build\":380,"
    "\"size\":5000,"
    "\"changelog\":\"quixote: update prompt\\nlibft: 4800 ppi "
    "\xc2\xb7 6300 ppi\"},\"state\":\"failed\",\"progress\":0,"
    "\"error\":\"the slot does not read back as the image\"}");
  /* the flash fails at the first erase: failed, nothing left */
  start_install();
  g_fake.failing_erase = 1;
  CHECK(sc_update_add(&g_update, g_image, 300) == -1);
  CHECK(g_update.state == SC_UPDATE_FAILED);
  check_erased_up_to(SECTOR_BYTES);
  /* failed: a new check, then Install again works */
  start_install();
  sc_update_fail_download(&g_update, "gone");
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_NOT_IDLE);
  CHECK(check_with(MANIFEST, sizeof MANIFEST - 1) == 0);
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED);
  CHECK(sc_update_add(&g_update, g_image, IMAGE_BYTES) == 0);
  CHECK(sc_update_finish(&g_update) == 0);
  CHECK(sc_update_verify_step(&g_update) == SC_UPDATE_READY);
}

/* each change of what GET /api/update answers told once (the page asks
 * again on it, never by time); a refusal tells nothing; the progress at
 * each whole percent */
static void test_update_told(void) {
  ft_err error = {""};
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  /* the start */
  CHECK(g_changes == 1);
  CHECK(sc_update_begin_check(&g_update, &error) == 0 && g_changes == 2);
  CHECK(sc_update_begin_check(&g_update, &error) == -1 && g_changes == 2);
  CHECK(sc_update_take_manifest(&g_update, MANIFEST, sizeof MANIFEST - 1) ==
          0 &&
        g_changes == 3);
  g_is_busy = true;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_BUSY &&
        g_changes == 3);
  g_is_busy = false;
  CHECK(sc_update_begin_install(&g_update) == SC_UPDATE_INSTALL_STARTED &&
        g_changes == 4);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) ==
          -1 &&
        g_changes == 4);
  /* 5000 bytes: under 50 less than a percent; 50 one; 60 still one */
  make_image(g_image, IMAGE_BYTES);
  CHECK(sc_update_add(&g_update, g_image, 49) == 0 && g_changes == 4);
  CHECK(sc_update_add(&g_update, g_image + 49, 1) == 0 && g_changes == 5);
  CHECK(sc_update_add(&g_update, g_image + 50, 10) == 0 && g_changes == 5);
  CHECK(sc_update_add(&g_update, g_image + 60, IMAGE_BYTES - 60) == 0 &&
        g_changes == 6);
  CHECK(sc_update_finish(&g_update) == 0 && g_changes == 7);
  CHECK(sc_update_verify_step(&g_update) == SC_UPDATE_READY && g_changes == 8);
  /* a failure is a change too */
  start_update("1.0.0-alpha1", OLDER_BUILD, SC_UPDATE_CHANNEL_RELEASE);
  CHECK(sc_update_begin_check(&g_update, &error) == 0);
  sc_update_fail_check(&g_update, "no network");
  CHECK(g_update.state == SC_UPDATE_FAILED && g_changes == 3);
  CHECK(sc_update_set_channel(&g_update, SC_UPDATE_CHANNEL_MAIN, &error) == 0 &&
        g_changes == 4);
}

int main(void) {
  CHECK(sc_update_psa_init(&g_psa) == 0);
  test_parse_good();
  test_parse_refused();
  test_signature();
  test_writer_good();
  test_writer_refused();
  test_writer_mismatch();
  test_writer_faults();
  test_update_install();
  test_update_checks();
  test_update_order();
  test_update_failures();
  test_update_told();
  return TEST_DONE();
}
