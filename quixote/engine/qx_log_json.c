/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_log_json.h"

#define FIRST_PLAIN_CONTINUATION_BYTE 0x80
#define CONTINUATION_BYTE_MASK 0xc0
#define CONTINUATION_BITS_MASK 0x3f
#define FIRST_CONTROL_AFTER_CONTROLS 32

static size_t utf8_sequence_length_or_zero(const uint8_t* at, size_t left) {
  uint8_t first = at[0];
  size_t length;
  uint32_t code_point;
  uint32_t smallest_code_point;
  if(first < 0x80) return 1;
  if(first >= 0xc2 && first <= 0xdf) {
    length = 2;
    code_point = first & 0x1f;
    smallest_code_point = 0x80;
  } else if((first & 0xf0) == 0xe0) {
    length = 3;
    code_point = first & 0x0f;
    smallest_code_point = 0x800;
  } else if(first >= 0xf0 && first <= 0xf4) {
    length = 4;
    code_point = first & 0x07;
    smallest_code_point = 0x10000;
  } else {
    return 0;
  }
  if(length > left) return 0;
  for(size_t i = 1; i < length; i++) {
    if((at[i] & CONTINUATION_BYTE_MASK) != FIRST_PLAIN_CONTINUATION_BYTE)
      return 0;
    code_point = (code_point << 6) | (at[i] & CONTINUATION_BITS_MASK);
  }
  if(code_point < smallest_code_point || code_point > 0x10ffff) return 0;
  if(code_point >= 0xd800 && code_point <= 0xdfff) return 0;
  return length;
}

bool qx_log_is_utf8(qx_log_text text) {
  size_t at = 0;
  while(at < text.length) {
    size_t length =
      utf8_sequence_length_or_zero(text.bytes + at, text.length - at);
    if(length == 0) return false;
    at += length;
  }
  return true;
}

static bool needs_escape(uint8_t byte) {
  return byte == '"' || byte == '\\' || byte < FIRST_CONTROL_AFTER_CONTROLS;
}

static int32_t append_escape(qx_out* out, uint8_t byte, ft_err* error) {
  if(byte == '"' || byte == '\\') {
    char escaped[2] = {'\\', (char)byte};
    return qx_out_append_bytes(out, escaped, sizeof escaped, error);
  }
  return qx_out_append_format(out, error, "\\u%04x", (unsigned)byte);
}

int32_t qx_log_append_text_body(qx_out* out, qx_log_text text, ft_err* error) {
  size_t plain_start = 0;
  for(size_t i = 0; i < text.length; i++) {
    if(needs_escape(text.bytes[i]) == false) continue;
    if(qx_out_append_bytes(out, text.bytes + plain_start, i - plain_start,
                           error) != 0 ||
       append_escape(out, text.bytes[i], error) != 0)
      return -1;
    plain_start = i + 1;
  }
  return qx_out_append_bytes(out, text.bytes + plain_start,
                             text.length - plain_start, error);
}

int32_t qx_log_append_text(qx_out* out, qx_log_text text, ft_err* error) {
  if(qx_out_append_bytes(out, "\"", 1, error) != 0 ||
     qx_log_append_text_body(out, text, error) != 0)
    return -1;
  return qx_out_append_bytes(out, "\"", 1, error);
}

int32_t qx_log_append_id(qx_out* out, qx_log_id id, ft_err* error) {
  return qx_out_append_format(out, error, "\"%llu.%llu\"",
                              (unsigned long long)id.block,
                              (unsigned long long)id.line);
}
