/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_microcode.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_sha256.h"

const ft_microcode_entry ft_microcode_tested[] = {
  {"d8d7188574c52b255cf7940bef7cc9192f744693aabc1f735758b7fecdec65f3",
   "M333 (FlexColor 3.6.6 to 4.8.13)", "Flextight Precision II"},
};

const uint32_t ft_microcode_tested_count =
  sizeof ft_microcode_tested / sizeof ft_microcode_tested[0];

ft_microcode_match ft_match_microcode_digest(
  const uint8_t digest[FT_SHA256_DIGEST_BYTES], size_t file_length_bytes,
  const ft_microcode_entry* known_list, uint32_t known_count) {
  ft_microcode_match match;
  ft_sha256_hex(digest, match.sha256);
  match.entry = NULL;
  if(file_length_bytes != FT_MICROCODE_BYTES) {
    match.result = FT_MICROCODE_WRONG_SIZE;
    return match;
  }
  match.result = FT_MICROCODE_UNKNOWN;
  for(uint32_t index = 0; index < known_count; index++) {
    if(strcmp(known_list[index].file_sha256_lower_hex, match.sha256) == 0) {
      match.result = FT_MICROCODE_OK;
      match.entry = &known_list[index];
      break;
    }
  }
  return match;
}

ft_microcode_match ft_check_microcode(const uint8_t* file_bytes_or_null,
                                      size_t file_length_bytes,
                                      const ft_microcode_entry* known_list,
                                      uint32_t known_count) {
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  ft_sha256(file_bytes_or_null, file_length_bytes, digest);
  return ft_match_microcode_digest(digest, file_length_bytes, known_list,
                                   known_count);
}
