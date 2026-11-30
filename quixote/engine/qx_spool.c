/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_spool: the spool's tail read (qx_spool.h). */
#include "qx_spool.h"

#include <string.h>

/* a record's head: type (1 byte), index (4), length (4) */
#define HEAD_BYTES 9
/* where the length lies in the head */
#define LENGTH_AT 5

/* the four bytes at bytes, little-endian */
static uint32_t read_little_endian32(const uint8_t* bytes) {
  /* the lowest byte first: each next one 8 bits higher */
  return (uint32_t)bytes[0] |
         (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 |
         (uint32_t)bytes[3] << 24;
}

/* a letter, a digit or _: what JS's \w matches (no u flag: ASCII only) */
static bool is_word_byte(uint8_t byte) {
  return (byte >= 'a' && byte <= 'z') ||
         (byte >= 'A' && byte <= 'Z') ||
         (byte >= '0' && byte <= '9') ||
         byte == '_';
}

/* text (length bytes) as the page read it, /^crop=0\b/ on its UTF-8: a
 * byte order mark first is dropped (TextDecoder does), and after the 0
 * nothing, or no word character (a byte from 0x80 starts a character
 * \w never matches) */
static bool is_crop_zero(const uint8_t* text, size_t length) {
  static const uint8_t MARK[] = {0xef, 0xbb, 0xbf};
  static const char CROP_ZERO[] = "crop=0";
  if(length >= sizeof MARK && memcmp(text, MARK, sizeof MARK) == 0) {
    text += sizeof MARK;
    length -= sizeof MARK;
  }
  size_t prefix = sizeof CROP_ZERO - 1;
  if(length < prefix || memcmp(text, CROP_ZERO, prefix) != 0) return false;
  return length == prefix || is_word_byte(text[prefix]) == false;
}

bool qx_spool_ends_whole(const uint8_t* tail, size_t length) {
  for(size_t at = 0; at + HEAD_BYTES <= length; at++) {
    size_t rest = length - at - HEAD_BYTES;
    if(tail[at] == QX_SPOOL_END &&
       read_little_endian32(tail + at + LENGTH_AT) == rest) {
      return is_crop_zero(tail + at + HEAD_BYTES, rest);
    }
  }
  return false;
}
