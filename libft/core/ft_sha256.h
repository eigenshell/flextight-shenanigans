/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SHA256_H
#define FT_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define FT_SHA256_DIGEST_BYTES 32
#define FT_SHA256_HEX_BYTES 65
#define FT_SHA256_BLOCK_BYTES 64

typedef struct ft_sha256_state {
  uint32_t hash_words_h0_to_h7[8];
  uint64_t fed_length_bytes;
  uint8_t partial_block[FT_SHA256_BLOCK_BYTES];
  uint32_t partial_block_used_bytes;
} ft_sha256_state;

void ft_sha256_begin(ft_sha256_state* state);

void ft_sha256_add(ft_sha256_state* state, const uint8_t* data,
                   size_t data_length_bytes);

void ft_sha256_end(ft_sha256_state* state_used_up,
                   uint8_t digest[FT_SHA256_DIGEST_BYTES]);

void ft_sha256(const uint8_t* data, size_t data_length_bytes,
               uint8_t digest[FT_SHA256_DIGEST_BYTES]);

void ft_sha256_hex(const uint8_t digest[FT_SHA256_DIGEST_BYTES],
                   char lower_case_hex[FT_SHA256_HEX_BYTES]);

#endif
