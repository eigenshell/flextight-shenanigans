/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_sha256.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* the message length at the end of the last block: a 64-bit number */
#define LENGTH_FIELD_BYTES 8
/* the first padding byte: a single 1 bit, then zeros */
#define PADDING_FIRST_BYTE 0x80

/* The 64 round constants K0..K63 (FIPS 180-4 4.2.2): the first 32 bits
 * of the fractional parts of the cube roots of the first 64 primes. */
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

/* The initial hash words H0..H7 (FIPS 180-4 5.3.3): the first 32 bits of
 * the fractional parts of the square roots of the first 8 primes. */
static const uint32_t INITIAL_HASH[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                         0xa54ff53a, 0x510e527f, 0x9b05688c,
                                         0x1f83d9ab, 0x5be0cd19};

/* value turned right by count bits: the bits that fall off the right
 * come back in on the left (FIPS 180-4's ROTR) */
static uint32_t rotate_right(uint32_t value, uint32_t count) {
  return (value >> count) | (value << (32 - count));
}

/* Four bytes, most significant first, as one word. Each byte is shifted
 * to its place and the four are ORed together. */
static uint32_t read_word(const uint8_t* bytes) {
  return ((uint32_t)bytes[0] << 24) |
         ((uint32_t)bytes[1] << 16) |
         ((uint32_t)bytes[2] << 8) |
         (uint32_t)bytes[3];
}

/* Hash one 64-byte block into state->hash (FIPS 180-4 6.2.2). */
static void hash_block(ft_sha256_state* state, const uint8_t* block) {
  /* the message schedule W0..W63: the block's 16 words, then 48 more
   * mixed from them */
  uint32_t schedule[64];
  for(uint32_t index = 0; index < 16; index++) {
    schedule[index] = read_word(block + 4 * index);
  }
  for(uint32_t index = 16; index < 64; index++) {
    uint32_t before_15 = schedule[index - 15];
    uint32_t before_2 = schedule[index - 2];
    /* sigma0 and sigma1 of FIPS 180-4 (4.6), the small ones */
    uint32_t small_sigma0 = rotate_right(before_15, 7) ^
                            rotate_right(before_15, 18) ^
                            (before_15 >> 3);
    uint32_t small_sigma1 = rotate_right(before_2, 17) ^
                            rotate_right(before_2, 19) ^
                            (before_2 >> 10);
    schedule[index] =
      small_sigma1 + schedule[index - 7] + small_sigma0 + schedule[index - 16];
  }

  /* the working variables a..h start as the hash so far */
  uint32_t a = state->hash[0];
  uint32_t b = state->hash[1];
  uint32_t c = state->hash[2];
  uint32_t d = state->hash[3];
  uint32_t e = state->hash[4];
  uint32_t f = state->hash[5];
  uint32_t g = state->hash[6];
  uint32_t h = state->hash[7];
  for(uint32_t round = 0; round < 64; round++) {
    /* Sigma1 and Sigma0 of FIPS 180-4 (4.4, 4.5), the big ones */
    uint32_t big_sigma1 =
      rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
    /* Ch: each bit from f where e has a 1, else from g */
    uint32_t choose = (e & f) ^ (~e & g);
    uint32_t temporary1 =
      h + big_sigma1 + choose + ROUND_CONSTANTS[round] + schedule[round];
    uint32_t big_sigma0 =
      rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
    /* Maj: each bit as most of a, b and c have it */
    uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
    uint32_t temporary2 = big_sigma0 + majority;
    h = g;
    g = f;
    f = e;
    e = d + temporary1;
    d = c;
    c = b;
    b = a;
    a = temporary1 + temporary2;
  }
  /* every addition wraps modulo 2^32, as uint32_t arithmetic does */
  state->hash[0] += a;
  state->hash[1] += b;
  state->hash[2] += c;
  state->hash[3] += d;
  state->hash[4] += e;
  state->hash[5] += f;
  state->hash[6] += g;
  state->hash[7] += h;
}

void ft_sha256_begin(ft_sha256_state* state) {
  memcpy(state->hash, INITIAL_HASH, sizeof state->hash);
  state->length_bytes = 0;
  state->block_used = 0;
}

void ft_sha256_add(ft_sha256_state* state, const uint8_t* data, size_t length) {
  state->length_bytes += length;
  size_t offset = 0;
  while(offset < length) {
    /* as many bytes as still fit the block, or as are left */
    size_t room = FT_SHA256_BLOCK_BYTES - state->block_used;
    size_t take = length - offset < room ? length - offset : room;
    memcpy(state->block + state->block_used, data + offset, take);
    /* safe: take is at most room, which is at most 64 */
    state->block_used += (uint32_t)take;
    offset += take;
    if(state->block_used == FT_SHA256_BLOCK_BYTES) {
      hash_block(state, state->block);
      state->block_used = 0;
    }
  }
}

void ft_sha256_end(ft_sha256_state* state, uint8_t digest[FT_SHA256_BYTES]) {
  /* the message length in bits, before the padding is added */
  uint64_t length_bits = state->length_bytes * 8;

  /* the padding: one 1 bit (0x80), then zeros until 8 bytes are left
   * in a block, then the length. A block too full for the length is
   * hashed and a fresh one started. */
  state->block[state->block_used] = PADDING_FIRST_BYTE;
  state->block_used++;
  if(state->block_used > FT_SHA256_BLOCK_BYTES - LENGTH_FIELD_BYTES) {
    memset(state->block + state->block_used, 0,
           FT_SHA256_BLOCK_BYTES - state->block_used);
    hash_block(state, state->block);
    state->block_used = 0;
  }
  memset(state->block + state->block_used, 0,
         FT_SHA256_BLOCK_BYTES - LENGTH_FIELD_BYTES - state->block_used);
  /* the length, most significant byte first: byte k holds bits
   * 56 - 8k .. 63 - 8k */
  for(uint32_t index = 0; index < LENGTH_FIELD_BYTES; index++) {
    state->block[FT_SHA256_BLOCK_BYTES - LENGTH_FIELD_BYTES + index] =
      (uint8_t)(length_bits >> (56 - 8 * index));
  }
  hash_block(state, state->block);
  state->block_used = 0;

  /* each hash word as four bytes, most significant first */
  for(uint32_t word = 0; word < 8; word++) {
    digest[4 * word] = (uint8_t)(state->hash[word] >> 24);
    digest[4 * word + 1] = (uint8_t)(state->hash[word] >> 16);
    digest[4 * word + 2] = (uint8_t)(state->hash[word] >> 8);
    digest[4 * word + 3] = (uint8_t)state->hash[word];
  }
}

void ft_sha256(const uint8_t* data, size_t length,
               uint8_t digest[FT_SHA256_BYTES]) {
  ft_sha256_state state;
  ft_sha256_begin(&state);
  ft_sha256_add(&state, data, length);
  ft_sha256_end(&state, digest);
}

void ft_sha256_hex(const uint8_t digest[FT_SHA256_BYTES],
                   char hex[FT_SHA256_HEX_BYTES]) {
  static const char DIGITS[] = "0123456789abcdef";
  for(uint32_t index = 0; index < FT_SHA256_BYTES; index++) {
    /* the high 4 bits, then the low 4 bits */
    hex[2 * index] = DIGITS[digest[index] >> 4];
    hex[2 * index + 1] = DIGITS[digest[index] & 0x0f];
  }
  hex[2 * FT_SHA256_BYTES] = '\0';
}
