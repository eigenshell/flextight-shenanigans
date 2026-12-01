/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_sha256.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MESSAGE_LENGTH_FIELD_BYTES 8
#define PADDING_ONE_BIT_THEN_ZEROS 0x80

static const uint32_t ROUND_CONSTANTS[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
  0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
  0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
  0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
  0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
  0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
  0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
  0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
  0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static const uint32_t INITIAL_HASH[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                         0xa54ff53a, 0x510e527f, 0x9b05688c,
                                         0x1f83d9ab, 0x5be0cd19};

static uint32_t rotate_right(uint32_t value, uint32_t count) {
  return (value >> count) | (value << (32 - count));
}

static uint32_t read_word_big_endian(const uint8_t* bytes) {
  return ((uint32_t)bytes[0] << 24) |
         ((uint32_t)bytes[1] << 16) |
         ((uint32_t)bytes[2] << 8) |
         (uint32_t)bytes[3];
}

static void write_word_big_endian(uint8_t* bytes, uint32_t word) {
  bytes[0] = (uint8_t)(word >> 24);
  bytes[1] = (uint8_t)(word >> 16);
  bytes[2] = (uint8_t)(word >> 8);
  bytes[3] = (uint8_t)word;
}

static uint32_t small_sigma0(uint32_t word) {
  return rotate_right(word, 7) ^ rotate_right(word, 18) ^ (word >> 3);
}

static uint32_t small_sigma1(uint32_t word) {
  return rotate_right(word, 17) ^ rotate_right(word, 19) ^ (word >> 10);
}

static uint32_t big_sigma0(uint32_t word) {
  return rotate_right(word, 2) ^
         rotate_right(word, 13) ^
         rotate_right(word, 22);
}

static uint32_t big_sigma1(uint32_t word) {
  return rotate_right(word, 6) ^
         rotate_right(word, 11) ^
         rotate_right(word, 25);
}

static uint32_t choose_bits_of_f_where_e_else_g(uint32_t e, uint32_t f,
                                                uint32_t g) {
  return (e & f) ^ (~e & g);
}

static uint32_t majority_bits(uint32_t a, uint32_t b, uint32_t c) {
  return (a & b) ^ (a & c) ^ (b & c);
}

static void write_u64_big_endian(uint8_t* bytes, uint64_t value) {
  for(uint32_t index = 0; index < 8; index++) {
    bytes[index] = (uint8_t)(value >> (56 - 8 * index));
  }
}

static void hash_block(ft_sha256_state* state, const uint8_t* block) {
  uint32_t message_schedule_w[64];
  for(uint32_t index = 0; index < 16; index++) {
    message_schedule_w[index] = read_word_big_endian(block + 4 * index);
  }
  for(uint32_t index = 16; index < 64; index++) {
    message_schedule_w[index] = small_sigma1(message_schedule_w[index - 2]) +
                                message_schedule_w[index - 7] +
                                small_sigma0(message_schedule_w[index - 15]) +
                                message_schedule_w[index - 16];
  }

  uint32_t a = state->hash_words_h0_to_h7[0];
  uint32_t b = state->hash_words_h0_to_h7[1];
  uint32_t c = state->hash_words_h0_to_h7[2];
  uint32_t d = state->hash_words_h0_to_h7[3];
  uint32_t e = state->hash_words_h0_to_h7[4];
  uint32_t f = state->hash_words_h0_to_h7[5];
  uint32_t g = state->hash_words_h0_to_h7[6];
  uint32_t h = state->hash_words_h0_to_h7[7];
  for(uint32_t round = 0; round < 64; round++) {
    uint32_t choose = choose_bits_of_f_where_e_else_g(e, f, g);
    uint32_t temporary1 = h +
                          big_sigma1(e) +
                          choose +
                          ROUND_CONSTANTS[round] +
                          message_schedule_w[round];
    uint32_t majority = majority_bits(a, b, c);
    uint32_t temporary2 = big_sigma0(a) + majority;
    h = g;
    g = f;
    f = e;
    e = d + temporary1;
    d = c;
    c = b;
    b = a;
    a = temporary1 + temporary2;
  }
  state->hash_words_h0_to_h7[0] += a;
  state->hash_words_h0_to_h7[1] += b;
  state->hash_words_h0_to_h7[2] += c;
  state->hash_words_h0_to_h7[3] += d;
  state->hash_words_h0_to_h7[4] += e;
  state->hash_words_h0_to_h7[5] += f;
  state->hash_words_h0_to_h7[6] += g;
  state->hash_words_h0_to_h7[7] += h;
}

void ft_sha256_begin(ft_sha256_state* state) {
  memcpy(state->hash_words_h0_to_h7, INITIAL_HASH,
         sizeof state->hash_words_h0_to_h7);
  state->fed_length_bytes = 0;
  state->partial_block_used_bytes = 0;
}

void ft_sha256_add(ft_sha256_state* state, const uint8_t* data,
                   size_t data_length_bytes) {
  state->fed_length_bytes += data_length_bytes;
  size_t offset = 0;
  while(offset < data_length_bytes) {
    size_t room = FT_SHA256_BLOCK_BYTES - state->partial_block_used_bytes;
    size_t take_at_most_room =
      data_length_bytes - offset < room ? data_length_bytes - offset : room;
    memcpy(state->partial_block + state->partial_block_used_bytes,
           data + offset, take_at_most_room);
    state->partial_block_used_bytes += (uint32_t)take_at_most_room;
    offset += take_at_most_room;
    if(state->partial_block_used_bytes == FT_SHA256_BLOCK_BYTES) {
      hash_block(state, state->partial_block);
      state->partial_block_used_bytes = 0;
    }
  }
}

void ft_sha256_end(ft_sha256_state* state_used_up,
                   uint8_t digest[FT_SHA256_DIGEST_BYTES]) {
  ft_sha256_state* state = state_used_up;
  uint64_t message_length_bits = state->fed_length_bytes * 8;

  state->partial_block[state->partial_block_used_bytes] =
    PADDING_ONE_BIT_THEN_ZEROS;
  state->partial_block_used_bytes++;
  bool is_too_full_for_length_field =
    state->partial_block_used_bytes >
    FT_SHA256_BLOCK_BYTES - MESSAGE_LENGTH_FIELD_BYTES;
  if(is_too_full_for_length_field) {
    memset(state->partial_block + state->partial_block_used_bytes, 0,
           FT_SHA256_BLOCK_BYTES - state->partial_block_used_bytes);
    hash_block(state, state->partial_block);
    state->partial_block_used_bytes = 0;
  }
  memset(state->partial_block + state->partial_block_used_bytes, 0,
         FT_SHA256_BLOCK_BYTES -
           MESSAGE_LENGTH_FIELD_BYTES -
           state->partial_block_used_bytes);
  write_u64_big_endian(
    state->partial_block + FT_SHA256_BLOCK_BYTES - MESSAGE_LENGTH_FIELD_BYTES,
    message_length_bits);
  hash_block(state, state->partial_block);
  state->partial_block_used_bytes = 0;

  for(uint32_t word = 0; word < 8; word++) {
    write_word_big_endian(digest + 4 * word, state->hash_words_h0_to_h7[word]);
  }
}

void ft_sha256(const uint8_t* data, size_t data_length_bytes,
               uint8_t digest[FT_SHA256_DIGEST_BYTES]) {
  ft_sha256_state state;
  ft_sha256_begin(&state);
  ft_sha256_add(&state, data, data_length_bytes);
  ft_sha256_end(&state, digest);
}

void ft_sha256_hex(const uint8_t digest[FT_SHA256_DIGEST_BYTES],
                   char lower_case_hex[FT_SHA256_HEX_BYTES]) {
  static const char DIGITS[] = "0123456789abcdef";
  for(uint32_t index = 0; index < FT_SHA256_DIGEST_BYTES; index++) {
    lower_case_hex[2 * index] = DIGITS[digest[index] >> 4];
    lower_case_hex[2 * index + 1] = DIGITS[digest[index] & 0x0f];
  }
  lower_case_hex[2 * FT_SHA256_DIGEST_BYTES] = '\0';
}
