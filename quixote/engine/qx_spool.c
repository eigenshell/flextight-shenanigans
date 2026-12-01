/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_spool.h"

#include <string.h>

#include "ft_endian.h"

static bool is_js_ascii_word_byte(uint8_t byte) {
  return (byte >= 'a' && byte <= 'z') ||
         (byte >= 'A' && byte <= 'Z') ||
         (byte >= '0' && byte <= '9') ||
         byte == '_';
}

static bool starts_with_the_word_crop_zero(const uint8_t* utf8_text,
                                           size_t length) {
  static const uint8_t BYTE_ORDER_MARK[] = {0xef, 0xbb, 0xbf};
  static const char CROP_ZERO[] = "crop=0";
  const uint8_t* text = utf8_text;
  if(length >= sizeof BYTE_ORDER_MARK &&
     memcmp(text, BYTE_ORDER_MARK, sizeof BYTE_ORDER_MARK) == 0) {
    text += sizeof BYTE_ORDER_MARK;
    length -= sizeof BYTE_ORDER_MARK;
  }
  size_t prefix = sizeof CROP_ZERO - 1;
  if(length < prefix || memcmp(text, CROP_ZERO, prefix) != 0) return false;
  return length == prefix || is_js_ascii_word_byte(text[prefix]) == false;
}

bool qx_spool_ends_whole(const uint8_t* spool_tail, size_t tail_length) {
  const uint8_t* tail = spool_tail;
  for(size_t at = 0; at + QX_SPOOL_RECORD_HEAD_BYTES <= tail_length; at++) {
    size_t rest = tail_length - at - QX_SPOOL_RECORD_HEAD_BYTES;
    const uint8_t* head = tail + at;
    if(head[QX_SPOOL_HEAD_TYPE_OFFSET] == QX_SPOOL_RECORD_TYPE_END &&
       ft_read_little_endian32(head + QX_SPOOL_HEAD_LENGTH_OFFSET) == rest) {
      return starts_with_the_word_crop_zero(head + QX_SPOOL_RECORD_HEAD_BYTES,
                                            rest);
    }
  }
  return false;
}
