/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_label.h"

#include <stddef.h>
#include <stdint.h>

#define FNV1A_32_OFFSET_BASIS 2166136261u
#define FNV1A_32_PRIME 16777619u

uint32_t ft_hash_label(const char* label_utf8, size_t label_bytes) {
  const unsigned char* bytes = (const unsigned char*)label_utf8;
  uint32_t hash = FNV1A_32_OFFSET_BASIS;
  for(size_t i = 0; i < label_bytes; i++) {
    hash ^= bytes[i];
    hash *= FNV1A_32_PRIME;
  }
  return hash;
}
