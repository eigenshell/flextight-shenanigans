/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_api_holders.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_holder.h"

#define NESTING_MAX 16
#define ESCAPED_BYTE_MAX 6
#define UTF8_CONTINUATION_MASK 0xC0
#define UTF8_CONTINUATION 0x80

typedef struct json_cursor {
  const uint8_t* at;
  const uint8_t* end;
} json_cursor;

static void skip_space(json_cursor* c) {
  while(c->at < c->end &&
        (*c->at == ' ' || *c->at == '\t' || *c->at == '\n' || *c->at == '\r'))
    c->at++;
}

static bool is_digit(const json_cursor* c) {
  return c->at < c->end && *c->at >= '0' && *c->at <= '9';
}

static bool is_hex_digit(uint8_t byte) {
  return (byte >= '0' && byte <= '9') ||
         (byte >= 'a' && byte <= 'f') ||
         (byte >= 'A' && byte <= 'F');
}

static size_t utf8_length_of_lead(uint8_t lead) {
  if(lead >= 0xC2 && lead <= 0xDF) return 2;
  if(lead >= 0xE0 && lead <= 0xEF) return 3;
  if(lead >= 0xF0 && lead <= 0xF4) return 4;
  return 0;
}

static bool skip_utf8_sequence(json_cursor* c) {
  size_t length = utf8_length_of_lead(*c->at);
  if(length == 0 || (size_t)(c->end - c->at) < length) return false;
  for(size_t index = 1; index < length; index++) {
    if((c->at[index] & UTF8_CONTINUATION_MASK) != UTF8_CONTINUATION)
      return false;
  }
  c->at += length;
  return true;
}

static bool skip_escape(json_cursor* c) {
  if(c->at >= c->end) return false;
  uint8_t kind = *c->at++;
  if(strchr("\"\\/bfnrt", kind) != NULL && kind != 0) return true;
  if(kind != 'u' || c->end - c->at < 4) return false;
  for(int digit = 0; digit < 4; digit++) {
    if(!is_hex_digit(*c->at++)) return false;
  }
  return true;
}

static bool skip_string(json_cursor* c) {
  if(c->at >= c->end || *c->at != '"') return false;
  c->at++;
  while(c->at < c->end) {
    uint8_t byte = *c->at;
    if(byte == '"') {
      c->at++;
      return true;
    }
    if(byte < ' ') return false;
    if(byte == '\\') {
      c->at++;
      if(!skip_escape(c)) return false;
    } else if(byte < 0x80) {
      c->at++;
    } else if(!skip_utf8_sequence(c)) {
      return false;
    }
  }
  return false;
}

static bool skip_digits(json_cursor* c) {
  if(!is_digit(c)) return false;
  while(is_digit(c)) c->at++;
  return true;
}

static bool skip_number(json_cursor* c) {
  if(c->at < c->end && *c->at == '-') c->at++;
  if(is_digit(c) && *c->at == '0') {
    c->at++;
  } else if(!skip_digits(c)) {
    return false;
  }
  if(c->at < c->end && *c->at == '.') {
    c->at++;
    if(!skip_digits(c)) return false;
  }
  if(c->at < c->end && (*c->at == 'e' || *c->at == 'E')) {
    c->at++;
    if(c->at < c->end && (*c->at == '+' || *c->at == '-')) c->at++;
    if(!skip_digits(c)) return false;
  }
  return true;
}

static bool skip_word(json_cursor* c, const char* word) {
  size_t length = strlen(word);
  if((size_t)(c->end - c->at) < length || memcmp(c->at, word, length) != 0)
    return false;
  c->at += length;
  return true;
}

static bool skip_value(json_cursor* c, int depth);

static bool skip_members(json_cursor* c, int depth, bool is_object) {
  char close = is_object ? '}' : ']';
  skip_space(c);
  if(c->at < c->end && *c->at == close) {
    c->at++;
    return true;
  }
  for(;;) {
    skip_space(c);
    if(is_object) {
      if(!skip_string(c)) return false;
      skip_space(c);
      if(c->at >= c->end || *c->at != ':') return false;
      c->at++;
    }
    if(!skip_value(c, depth + 1)) return false;
    skip_space(c);
    if(c->at >= c->end) return false;
    if(*c->at == close) {
      c->at++;
      return true;
    }
    if(*c->at != ',') return false;
    c->at++;
  }
}

static bool skip_value(json_cursor* c, int depth) {
  if(depth > NESTING_MAX) return false;
  skip_space(c);
  if(c->at >= c->end) return false;
  switch(*c->at) {
    case '{':
      c->at++;
      return skip_members(c, depth, true);
    case '[':
      c->at++;
      return skip_members(c, depth, false);
    case '"':
      return skip_string(c);
    case 't':
      return skip_word(c, "true");
    case 'f':
      return skip_word(c, "false");
    case 'n':
      return skip_word(c, "null");
    default:
      return skip_number(c);
  }
}

static bool is_one_json_object(const uint8_t* bytes, size_t length) {
  json_cursor c = {bytes, bytes + length};
  skip_space(&c);
  if(c.at >= c.end || *c.at != '{') return false;
  if(!skip_value(&c, 0)) return false;
  skip_space(&c);
  return c.at == c.end;
}

typedef enum stage {
  STAGE_OPEN,
  STAGE_KEY,
  STAGE_BODY,
  STAGE_CLOSE,
  STAGE_DONE
} stage;

typedef struct holders_text {
  stage stage;
  uint32_t index;
  const char* id;
  const uint8_t* bytes;
  size_t length;
  size_t offset;
  bool is_object;
} holders_text;

static size_t put_text(char* out, size_t capacity, const char* text) {
  size_t length = strlen(text);
  if(length > capacity) length = capacity;
  memcpy(out, text, length);
  return length;
}

static void begin_key(holders_text* text) {
  text->id = ft_get_holder_id_at(text->index);
  text->bytes = ft_get_holder_text(text->id, &text->length);
  text->offset = 0;
  text->is_object = is_one_json_object(text->bytes, text->length);
}

static size_t put_key(holders_text* text, char* out, size_t capacity) {
  size_t length = 0;
  if(text->index > 0) out[length++] = ',';
  out[length++] = '"';
  length += put_text(out + length, capacity - length, text->id);
  out[length++] = '"';
  out[length++] = ':';
  if(!text->is_object) out[length++] = '"';
  return length;
}

static size_t put_escaped_byte(char* out, uint8_t byte) {
  static const char HEX[] = "0123456789abcdef";
  if(byte == '"' || byte == '\\') {
    out[0] = '\\';
    out[1] = (char)byte;
    return 2;
  }
  if(byte >= ' ' && byte < 0x7F) {
    out[0] = (char)byte;
    return 1;
  }
  memcpy(out, "\\u00", 4);
  out[4] = HEX[byte >> 4];
  out[5] = HEX[byte & 0x0F];
  return ESCAPED_BYTE_MAX;
}

static size_t put_body(holders_text* text, char* out, size_t capacity) {
  size_t length = 0;
  if(text->is_object) {
    size_t left = text->length - text->offset;
    length = left < capacity ? left : capacity;
    memcpy(out, text->bytes + text->offset, length);
    text->offset += length;
    return length;
  }
  while(text->offset < text->length && capacity - length >= ESCAPED_BYTE_MAX)
    length += put_escaped_byte(out + length, text->bytes[text->offset++]);
  return length;
}

static bool is_body_done(const holders_text* text) {
  return text->offset >= text->length;
}

static int32_t next_holders_piece(void* state, char* out, size_t capacity) {
  holders_text* text = state;
  size_t length = 0;
  if(capacity < SC_API_PIECE_MAX) return -1;
  while(capacity - length >= SC_API_PIECE_MAX / 2 &&
        text->stage != STAGE_DONE) {
    switch(text->stage) {
      case STAGE_OPEN:
        out[length++] = '{';
        text->stage = ft_get_holder_id_at(0) == NULL ? STAGE_CLOSE : STAGE_KEY;
        break;
      case STAGE_KEY:
        begin_key(text);
        length += put_key(text, out + length, capacity - length);
        text->stage = STAGE_BODY;
        break;
      case STAGE_BODY:
        length += put_body(text, out + length, capacity - length - 1);
        if(!is_body_done(text)) break;
        if(!text->is_object) out[length++] = '"';
        text->index++;
        text->stage =
          ft_get_holder_id_at(text->index) == NULL ? STAGE_CLOSE : STAGE_KEY;
        break;
      case STAGE_CLOSE:
        out[length++] = '}';
        text->stage = STAGE_DONE;
        break;
      case STAGE_DONE:
        break;
    }
  }
  return (int32_t)length;
}

void sc_api_reply_holders(sc_api_reply* reply) {
  holders_text* text = sc_api_reply_state(reply, sizeof *text);
  memset(text, 0, sizeof *text);
  sc_api_reply_pieces(reply, 200, "application/json", "no-store",
                      SC_HTTP_NO_LENGTH, next_holders_piece, NULL, text);
}
