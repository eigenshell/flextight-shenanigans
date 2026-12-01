/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_microcode.h"
#include "ft_sha256.h"
#include "test/ftest.h"

#define SYNTHETIC_SHA256 \
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4"

static uint8_t synthetic_image[FT_MICROCODE_BYTES + 1];
static const ft_microcode_entry TEST_LIST[] = {
  {"0000000000000000000000000000000000000000000000000000000000000000",
   "not this one", "none"},
  {SYNTHETIC_SHA256, "synthetic", "the tests"},
};

static void make_synthetic(uint8_t* image, size_t length) {
  for(size_t index = 0; index < length; index++) {
    image[index] = (uint8_t)((index * 7 + 3) ^ (index >> 8));
  }
}

static void sha256_hex_in_one_call(const char* text, size_t length,
                                   char hex[FT_SHA256_HEX_BYTES]) {
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  ft_sha256((const uint8_t*)text, length, digest);
  ft_sha256_hex(digest, hex);
}

static void test_fips_180_4_one_block_vectors(void) {
  char hex[FT_SHA256_HEX_BYTES];
  sha256_hex_in_one_call("", 0, hex);
  CHECK(strcmp(hex,
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b"
               "7852b855") == 0);
  sha256_hex_in_one_call("abc", 3, hex);
  CHECK(strcmp(hex,
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61"
               "f20015ad") == 0);
}

static void test_448_bit_message_needs_a_second_padding_block(void) {
  char hex[FT_SHA256_HEX_BYTES];
  const char* two_blocks =
    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  sha256_hex_in_one_call(two_blocks, strlen(two_blocks), hex);
  CHECK(strcmp(hex,
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd4"
               "19db06c1") == 0);
}

static void test_fips_180_4_long_message_vector(void) {
  char hex[FT_SHA256_HEX_BYTES];
  const char* long_message =
    "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
    "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
  sha256_hex_in_one_call(long_message, strlen(long_message), hex);
  CHECK(strcmp(hex,
               "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac4503"
               "7afee9d1") == 0);
}

static void test_million_a_same_digest_in_pieces_of_1_63_64_1000(void) {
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
    uint8_t digest[FT_SHA256_DIGEST_BYTES];
    char hex[FT_SHA256_HEX_BYTES];
    ft_sha256_end(&state, digest);
    ft_sha256_hex(digest, hex);
    CHECK(strcmp(hex,
                 "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39"
                 "ccc7112cd0") == 0);
  }
}

static void test_microcode_is_16_chunks_of_4096_bytes(void) {
  CHECK(FT_MICROCODE_BYTES == 65536);
}

static void test_listed_hash_of_right_size_is_ok_with_its_entry(void) {
  ft_microcode_match match =
    ft_check_microcode(synthetic_image, FT_MICROCODE_BYTES, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_OK);
  CHECK(match.entry == &TEST_LIST[1]);
  CHECK(strcmp(match.sha256, SYNTHETIC_SHA256) == 0);
}

static void test_known_list_lacks_the_synthetic_image(void) {
  ft_microcode_match match =
    ft_check_microcode(synthetic_image, FT_MICROCODE_BYTES, ft_microcode_tested,
                       ft_microcode_tested_count);
  CHECK(match.result == FT_MICROCODE_UNKNOWN);
  CHECK(match.entry == NULL);
  CHECK(strcmp(match.sha256, SYNTHETIC_SHA256) == 0);
}

static void test_one_changed_byte_moves_the_hash_off_the_list(void) {
  synthetic_image[100] ^= 1;
  ft_microcode_match match =
    ft_check_microcode(synthetic_image, FT_MICROCODE_BYTES, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_UNKNOWN);
  CHECK(match.entry == NULL);
  synthetic_image[100] ^= 1;
}

static void test_wrong_size_still_names_the_hash(void) {
  ft_microcode_match match =
    ft_check_microcode(synthetic_image, FT_MICROCODE_BYTES - 1, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_WRONG_SIZE);
  CHECK(match.entry == NULL);
  CHECK(strlen(match.sha256) == 64);
  match =
    ft_check_microcode(synthetic_image, FT_MICROCODE_BYTES + 1, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_WRONG_SIZE);
  match = ft_check_microcode(NULL, 0, TEST_LIST, 2);
  CHECK(match.result == FT_MICROCODE_WRONG_SIZE);
  CHECK(strcmp(match.sha256,
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934c"
               "a495991b7852b855") == 0);
}

static void test_known_list_holds_only_the_precision_ii_file(void) {
  CHECK(ft_microcode_tested_count == 1);
  CHECK(strcmp(ft_microcode_tested[0].file_sha256_lower_hex,
               "d8d7188574c52b255cf7940bef7cc9192f744693aabc1f735758b7fecdec6"
               "5f3") == 0);
  CHECK(strlen(ft_microcode_tested[0].version) > 0);
  CHECK(strlen(ft_microcode_tested[0].models_tested_on) > 0);
}

int main(void) {
  test_fips_180_4_one_block_vectors();
  test_448_bit_message_needs_a_second_padding_block();
  test_fips_180_4_long_message_vector();
  test_million_a_same_digest_in_pieces_of_1_63_64_1000();
  make_synthetic(synthetic_image, FT_MICROCODE_BYTES);
  test_microcode_is_16_chunks_of_4096_bytes();
  test_listed_hash_of_right_size_is_ok_with_its_entry();
  test_known_list_lacks_the_synthetic_image();
  test_one_changed_byte_moves_the_hash_off_the_list();
  test_wrong_size_still_names_the_hash();
  test_known_list_holds_only_the_precision_ii_file();
  return TEST_DONE();
}
