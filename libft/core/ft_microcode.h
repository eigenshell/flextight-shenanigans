/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_MICROCODE_H
#define FT_MICROCODE_H

#include <stddef.h>
#include <stdint.h>

#include "ft_sha256.h"
#include "ft_upload.h"

#define FT_MICROCODE_BYTES (FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT)
#define FT_MICROCODE_UNVERIFIED_PHRASE \
  "I UNDERSTAND THE RISK, CONTINUE UPLOADING UNVERIFIED SCANNER FIRMWARE"

typedef struct ft_microcode_entry {
  const char* file_sha256_lower_hex;
  const char* version;
  const char* models_tested_on;
} ft_microcode_entry;

typedef enum ft_microcode_result {
  FT_MICROCODE_OK,
  FT_MICROCODE_WRONG_SIZE,
  FT_MICROCODE_UNKNOWN
} ft_microcode_result;

typedef struct ft_microcode_match {
  ft_microcode_result result;
  char sha256[FT_SHA256_HEX_BYTES];
  const ft_microcode_entry* entry;
} ft_microcode_match;

extern const ft_microcode_entry ft_microcode_tested[];
extern const uint32_t ft_microcode_tested_count;

ft_microcode_match ft_match_microcode_digest(
  const uint8_t digest[FT_SHA256_DIGEST_BYTES], size_t file_length_bytes,
  const ft_microcode_entry* known_list, uint32_t known_count);

ft_microcode_match ft_check_microcode(const uint8_t* file_bytes_or_null,
                                      size_t file_length_bytes,
                                      const ft_microcode_entry* known_list,
                                      uint32_t known_count);

#endif
