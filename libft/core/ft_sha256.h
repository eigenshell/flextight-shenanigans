/* SPDX-License-Identifier: GPL-2.0-or-later */
/* SHA-256 as FIPS 180-4 defines it, on its own: no heap, no files, the
 * same digest in the browser (wasm), on the RP2350 and on the host. Feed
 * the bytes in pieces of any size (begin, add, add, ..., end), or all at
 * once with ft_sha256. */
#ifndef FT_SHA256_H
#define FT_SHA256_H

#include <stddef.h>
#include <stdint.h>

/* bytes in a digest */
#define FT_SHA256_BYTES 32
/* a digest as lower-case hex, NUL included */
#define FT_SHA256_HEX_BYTES 65
/* bytes in one block of the message */
#define FT_SHA256_BLOCK_BYTES 64

/* A digest being worked out. Fill it with ft_sha256_begin first. */
typedef struct ft_sha256_state {
  /* the eight hash words H0..H7 so far */
  uint32_t hash[8];
  /* bytes fed so far, every piece together */
  uint64_t length_bytes;
  /* the block being filled: whole blocks are hashed at once */
  uint8_t block[FT_SHA256_BLOCK_BYTES];
  /* how many bytes of block are filled (0..63) */
  uint32_t block_used;
} ft_sha256_state;

/* Start a digest: state gets the initial hash words (FIPS 180-4 5.3.3). */
void ft_sha256_begin(ft_sha256_state* state);

/* Feed length bytes of data (any length, 0 too). */
void ft_sha256_add(ft_sha256_state* state, const uint8_t* data, size_t length);

/* Finish: pads the message (FIPS 180-4 5.1.1) and writes the digest.
 * state is used up: begin again for another message. */
void ft_sha256_end(ft_sha256_state* state, uint8_t digest[FT_SHA256_BYTES]);

/* The digest of length bytes of data, in one call. */
void ft_sha256(const uint8_t* data, size_t length,
               uint8_t digest[FT_SHA256_BYTES]);

/* digest as 64 lower-case hex digits and a NUL in hex. */
void ft_sha256_hex(const uint8_t digest[FT_SHA256_BYTES],
                   char hex[FT_SHA256_HEX_BYTES]);

#endif
