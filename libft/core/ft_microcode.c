/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_microcode.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_sha256.h"

/* The list. Only files tested on a scanner go on it; a new FlexColor
 * release with other bytes, or another model's file (Microcod.a3,
 * microcod.dtp), stays off until it was. */
const ft_microcode_entry ft_microcode_known[] = {
  /* MICROCOD.3XX of FlexColor 3.6.6, 4.0.3, 4.8.9 (Windows) and 4.8.13
   * (macOS): the same file in all four. It answers INQUIRY as
   * "Imacon  FlexTight II    M333". */
  {"d8d7188574c52b255cf7940bef7cc9192f744693aabc1f735758b7fecdec65f3",
   "M333 (FlexColor 3.6.6 to 4.8.13)", "Flextight Precision II"},
};

const uint32_t ft_microcode_known_count =
  sizeof ft_microcode_known / sizeof ft_microcode_known[0];

ft_microcode_match ft_check_microcode(const uint8_t* image, size_t length,
                                      const ft_microcode_entry* known,
                                      uint32_t known_count) {
  ft_microcode_match match;
  uint8_t digest[FT_SHA256_BYTES];
  ft_sha256(image, length, digest);
  ft_sha256_hex(digest, match.sha256);
  match.entry = NULL;
  if(length != FT_MICROCODE_BYTES) {
    match.result = FT_MICROCODE_WRONG_SIZE;
    return match;
  }
  match.result = FT_MICROCODE_UNKNOWN;
  for(uint32_t index = 0; index < known_count; index++) {
    if(strcmp(known[index].sha256, match.sha256) == 0) {
      match.result = FT_MICROCODE_OK;
      match.entry = &known[index];
      break;
    }
  }
  return match;
}
