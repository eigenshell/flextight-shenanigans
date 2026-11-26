/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_sha256 against the FIPS 180-4 example vectors (NIST's "SHA256.pdf",
 * "SHA256ShortMsg"), whole and in pieces; ft_check_microcode on a
 * synthetic 64 KiB image whose hash is on a list of this test's own (no
 * MICROCOD file is ever used here). */
#include <stdint.h>
#include <string.h>

#include "ft_microcode.h"
#include "ft_sha256.h"
#include "test/ftest.h"

/* the synthetic image: byte i is ((i * 7 + 3) XOR (i >> 8)) & 0xff, 64
 * KiB (tests/test_ftwebd_microcode.py makes the same) */
#define SYNTHETIC_SHA256 \
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4"

static void make_synthetic(uint8_t* image, size_t length) {
  for(size_t index = 0; index < length; index++) {
    image[index] = (uint8_t)((index * 7 + 3) ^ (index >> 8));
  }
}

/* text's digest in one call, as hex */
static void hex_of(const char* text, size_t length,
                   char hex[FT_SHA256_HEX_BYTES]) {
  uint8_t digest[FT_SHA256_BYTES];
  ft_sha256((const uint8_t*)text, length, digest);
  ft_sha256_hex(digest, hex);
}

static void test_vectors(void) {
  char hex[FT_SHA256_HEX_BYTES];
  hex_of("", 0, hex);
  CHECK(strcmp(hex,
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b"
               "7852b855") == 0);
  hex_of("abc", 3, hex);
  CHECK(strcmp(hex,
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61"
               "f20015ad") == 0);
  /* 448 bits: the length no longer fits the first block's padding */
  const char* two_blocks =
    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  hex_of(two_blocks, strlen(two_blocks), hex);
  CHECK(strcmp(hex,
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd4"
               "19db06c1") == 0);
  const char* long_message =
    "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
    "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
  hex_of(long_message, strlen(long_message), hex);
  CHECK(strcmp(hex,
               "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac4503"
               "7afee9d1") == 0);
}

/* one million 'a', fed in pieces of 1, 63, 64 and 1000 bytes: the same
 * digest whichever way it is cut */
static void test_pieces(void) {
  static const size_t PIECES[] = {1, 63, 64, 1000};
  static uint8_t letters[1000];
  memset(letters, 'a', sizeof letters);
  for(size_t kind = 0; kind < sizeof PIECES / sizeof PIECES[0]; kind++) {
    ft_sha256_state state;
    ft_sha256_begin(&state);
    size_t left = 1000000;
    while(left > 0) {
      size_t take = left < PIECES[kind] ? left : PIECES[kind];
      ft_sha256_add(&state, letters, take);
      left -= take;
    }
    uint8_t digest[FT_SHA256_BYTES];
    char hex[FT_SHA256_HEX_BYTES];
    ft_sha256_end(&state, digest);
    ft_sha256_hex(digest, hex);
    CHECK(strcmp(hex,
                 "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39"
                 "ccc7112cd0") == 0);
  }
}

static void test_check(void) {
  static uint8_t image[FT_MICROCODE_BYTES + 1];
  static const ft_microcode_entry TEST_LIST[] = {
    {"0000000000000000000000000000000000000000000000000000000000000000",
     "not this one", "none"},
    {SYNTHETIC_SHA256, "synthetic", "the tests"},
  };
  make_synthetic(image, FT_MICROCODE_BYTES);

  CHECK(FT_MICROCODE_BYTES == 65536);
  ft_microcode_match match =
    ft_check_microcode(image, FT_MICROCODE_BYTES, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_OK);
  CHECK(match.entry == &TEST_LIST[1]);
  CHECK(strcmp(match.sha256, SYNTHETIC_SHA256) == 0);

  /* libft's own list does not hold the synthetic image */
  match = ft_check_microcode(image, FT_MICROCODE_BYTES, ft_microcode_known,
                             ft_microcode_known_count);
  CHECK(match.result == FT_MICROCODE_UNKNOWN);
  CHECK(match.entry == NULL);
  CHECK(strcmp(match.sha256, SYNTHETIC_SHA256) == 0);

  /* one byte changed: the hash moves off the list */
  image[100] ^= 1;
  match = ft_check_microcode(image, FT_MICROCODE_BYTES, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_UNKNOWN);
  CHECK(match.entry == NULL);
  image[100] ^= 1;

  /* a byte short, a byte long, nothing: the wrong size, hash still named */
  match = ft_check_microcode(image, FT_MICROCODE_BYTES - 1, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_WRONG_SIZE);
  CHECK(match.entry == NULL);
  CHECK(strlen(match.sha256) == 64);
  match = ft_check_microcode(image, FT_MICROCODE_BYTES + 1, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_WRONG_SIZE);
  match = ft_check_microcode(NULL, 0, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_WRONG_SIZE);
  CHECK(strcmp(match.sha256,
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934c"
               "a495991b7852b855") == 0);

  /* the known list: one entry today, the Precision II's tested file */
  CHECK(ft_microcode_known_count == 1);
  CHECK(strcmp(ft_microcode_known[0].sha256,
               "d8d7188574c52b255cf7940bef7cc9192f744693aabc1f735758b7fecdec6"
               "5f3") == 0);
  CHECK(strlen(ft_microcode_known[0].version) > 0);
  CHECK(strlen(ft_microcode_known[0].models) > 0);
}

int main(void) {
  test_vectors();
  test_pieces();
  test_check();
  return TEST_DONE();
}
