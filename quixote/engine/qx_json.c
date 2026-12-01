/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_json: JSON read into a tree, changed and written back (qx_json.h). */
#include "qx_json.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* deeper than this is refused (each level is a C call: the wasm stack is
 * 1 MB); the page's records nest four deep */
#define MAX_DEPTH 256
/* a number's text is copied here for strtod; longer ones are refused */
#define MAX_NUMBER_TEXT 400

/* where the reader is in the text */
typedef struct reader {
  /* the text and its length */
  const char* text;
  size_t length;
  /* the next byte to read */
  size_t at;
  /* how many arrays and objects the reader is inside */
  int depth;
  /* the first failure; message empty while none */
  ft_err* error;
} reader;

static qx_json* new_value(qx_json_type type) {
  qx_json* value = calloc(1, sizeof *value);
  if(value != NULL) value->type = type;
  return value;
}

qx_json* qx_json_new_null(void) { return new_value(QX_JSON_NULL); }

qx_json* qx_json_new_number(double number) {
  qx_json* value = new_value(QX_JSON_NUMBER);
  if(value != NULL) value->number = number;
  return value;
}

qx_json* qx_json_new_bool(bool is_true) {
  qx_json* value = new_value(QX_JSON_BOOL);
  if(value != NULL) value->is_true = is_true;
  return value;
}

void qx_json_free(qx_json* value) {
  if(value == NULL) return;
  qx_json* member = value->first;
  while(member != NULL) {
    qx_json* next = member->next;
    qx_json_free(member);
    member = next;
  }
  free(value->string);
  free(value->key);
  free(value);
}

/* a copy of length bytes with a NUL after them; NULL when memory ran out */
static char* copy_bytes(const char* bytes, size_t length) {
  char* copy = malloc(length + 1);
  if(copy == NULL) return NULL;
  memcpy(copy, bytes, length);
  copy[length] = '\0';
  return copy;
}

/* value appended to container's members (no key check) */
static void append_member(qx_json* container, qx_json* value) {
  if(container->last == NULL) {
    container->first = value;
  } else {
    container->last->next = value;
  }
  container->last = value;
  container->count++;
}

qx_json* qx_json_new_copy(const qx_json* value) {
  qx_json* copy = new_value(value->type);
  if(copy == NULL) return NULL;
  copy->is_true = value->is_true;
  copy->number = value->number;
  if(value->string != NULL) {
    copy->string = copy_bytes(value->string, value->string_length);
    copy->string_length = value->string_length;
    if(copy->string == NULL) {
      qx_json_free(copy);
      return NULL;
    }
  }
  for(const qx_json* member = value->first; member != NULL;
      member = member->next) {
    qx_json* member_copy = qx_json_new_copy(member);
    if(member_copy == NULL) {
      qx_json_free(copy);
      return NULL;
    }
    if(member->key != NULL) {
      member_copy->key = copy_bytes(member->key, member->key_length);
      member_copy->key_length = member->key_length;
      if(member_copy->key == NULL) {
        qx_json_free(member_copy);
        qx_json_free(copy);
        return NULL;
      }
    }
    append_member(copy, member_copy);
  }
  return copy;
}

bool qx_json_is_object(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_OBJECT;
}

/* object's member whose key is key_length bytes of key, or NULL */
static qx_json* find_member(const qx_json* object, const char* key,
                            size_t key_length) {
  if(qx_json_is_object(object) == false) return NULL;
  for(qx_json* member = object->first; member != NULL; member = member->next) {
    if(member->key_length == key_length &&
       memcmp(member->key, key, key_length) == 0) {
      return member;
    }
  }
  return NULL;
}

qx_json* qx_json_get(const qx_json* object, const char* key) {
  return find_member(object, key, strlen(key));
}

bool qx_json_is_index_key(const qx_json* member, double* index) {
  /* 2^32 - 2: the largest array index */
  const double LARGEST_INDEX = 4294967294.0;
  const char* key = member->key;
  size_t length = member->key_length;
  if(key == NULL || length == 0 || length > 10) return false;
  if(key[0] == '0' && length > 1) return false;
  double value = 0;
  for(size_t i = 0; i < length; i++) {
    if(key[i] < '0' || key[i] > '9') return false;
    value = value * 10 + (key[i] - '0');
  }
  *index = value;
  return value <= LARGEST_INDEX;
}

void qx_json_write_js_whole(double number, ft_text_buffer* buffer) {
  /* JS writes whole numbers from 1e21 on with an exponent */
  const double JS_EXPONENT_FROM = 1e21;
  if(fabs(number) < JS_EXPONENT_FROM) {
    ft_append_format(buffer, "%.0f", number);
    return;
  }
  for(int digits = 1; digits <= 17; digits++) {
    char text[32];
    ft_text_buffer try_buffer = {text, sizeof text, 0};
    ft_append_format(&try_buffer, "%.*g", digits, number);
    if(strtod(text, NULL) == number || digits == 17) {
      ft_append_text(buffer, text);
      return;
    }
  }
}

bool qx_json_string_is(const qx_json* value, const char* text) {
  if(value == NULL || value->type != QX_JSON_STRING) return false;
  size_t length = strlen(text);
  return value->string_length == length &&
         memcmp(value->string, text, length) == 0;
}

/* object[key] = value with key key_length bytes: JS's assignment. The old
 * member's place is kept: value takes over its key and its next. */
static int set_member(qx_json* object, char* key, size_t key_length,
                      qx_json* value) {
  qx_json* previous = NULL;
  for(qx_json* member = object->first; member != NULL; member = member->next) {
    if(member->key_length == key_length &&
       memcmp(member->key, key, key_length) == 0) {
      value->key = key;
      value->key_length = key_length;
      value->next = member->next;
      if(previous == NULL) {
        object->first = value;
      } else {
        previous->next = value;
      }
      if(object->last == member) object->last = value;
      member->next = NULL;
      qx_json_free(member);
      return 0;
    }
    previous = member;
  }
  value->key = key;
  value->key_length = key_length;
  append_member(object, value);
  return 0;
}

int qx_json_set(qx_json* object, const char* key, qx_json* value) {
  if(value == NULL) return -1;
  size_t key_length = strlen(key);
  char* key_copy = copy_bytes(key, key_length);
  if(qx_json_is_object(object) == false || key_copy == NULL) {
    free(key_copy);
    qx_json_free(value);
    return -1;
  }
  return set_member(object, key_copy, key_length, value);
}

void qx_json_remove(qx_json* object, const char* key) {
  if(qx_json_is_object(object) == false) return;
  size_t key_length = strlen(key);
  qx_json* previous = NULL;
  for(qx_json* member = object->first; member != NULL; member = member->next) {
    if(member->key_length == key_length &&
       memcmp(member->key, key, key_length) == 0) {
      if(previous == NULL) {
        object->first = member->next;
      } else {
        previous->next = member->next;
      }
      if(object->last == member) object->last = previous;
      object->count--;
      member->next = NULL;
      qx_json_free(member);
      return;
    }
    previous = member;
  }
}

/* ---- reading ---- */

/* Fail at the reader's byte: what came there (or the end). Returns NULL,
 * so a reader can write `return fail_here(r)`. Only the first failure is
 * kept. */
static qx_json* fail_here(reader* r) {
  if(r->error->message[0] != '\0') return NULL;
  if(r->at >= r->length) {
    ft_fail(r->error, "unexpected end of the text at byte %zu", r->at);
    return NULL;
  }
  unsigned char found = (unsigned char)r->text[r->at];
  if(found >= 0x20 && found < 0x7f) {
    ft_fail(r->error, "unexpected '%c' at byte %zu", found, r->at);
  } else {
    ft_fail(r->error, "unexpected byte 0x%02x at byte %zu", found, r->at);
  }
  return NULL;
}

static qx_json* fail_memory(reader* r) {
  if(r->error->message[0] == '\0') ft_fail(r->error, "out of memory");
  return NULL;
}

/* JSON's white space: space, tab, line feed, carriage return */
static void skip_space(reader* r) {
  while(r->at < r->length) {
    char c = r->text[r->at];
    if(c != ' ' && c != '\t' && c != '\n' && c != '\r') return;
    r->at++;
  }
}

/* whether the text at the reader is word (and step over it) */
static bool take_word(reader* r, const char* word) {
  size_t length = strlen(word);
  if(r->length - r->at < length) return false;
  if(memcmp(r->text + r->at, word, length) != 0) return false;
  r->at += length;
  return true;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

/* digits from the reader on; false when there is not one */
static bool take_digits(reader* r) {
  size_t start = r->at;
  while(r->at < r->length && is_digit(r->text[r->at])) r->at++;
  return r->at > start;
}

/* -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)? */
static qx_json* read_number(reader* r) {
  size_t start = r->at;
  if(r->text[r->at] == '-') r->at++;
  if(r->at < r->length && r->text[r->at] == '0') {
    r->at++;
  } else if(take_digits(r) == false) {
    return fail_here(r);
  }
  if(r->at < r->length && r->text[r->at] == '.') {
    r->at++;
    if(take_digits(r) == false) return fail_here(r);
  }
  if(r->at < r->length && (r->text[r->at] == 'e' || r->text[r->at] == 'E')) {
    r->at++;
    if(r->at < r->length && (r->text[r->at] == '+' || r->text[r->at] == '-'))
      r->at++;
    if(take_digits(r) == false) return fail_here(r);
  }
  size_t length = r->at - start;
  if(length >= MAX_NUMBER_TEXT) {
    ft_fail(r->error, "a number of %zu characters at byte %zu", length, start);
    return NULL;
  }
  /* strtod reads up to a NUL: the number copied out with one after it */
  char number_text[MAX_NUMBER_TEXT];
  memcpy(number_text, r->text + start, length);
  number_text[length] = '\0';
  qx_json* value = new_value(QX_JSON_NUMBER);
  if(value == NULL) return fail_memory(r);
  /* JSON.parse: past the double's range is infinite, as strtod's HUGE_VAL */
  value->number = strtod(number_text, NULL);
  return value;
}

/* the value of one hex digit, or -1 */
static int hex_value(char c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/* four hex digits after \u -> their value, or -1 */
static int32_t read_hex4(reader* r) {
  if(r->length - r->at < 4) return -1;
  int32_t value = 0;
  for(int i = 0; i < 4; i++) {
    int digit = hex_value(r->text[r->at + (size_t)i]);
    if(digit < 0) return -1;
    value = value * 16 + digit;
  }
  r->at += 4;
  return value;
}

/* code point as UTF-8 at out (room for 4); the number of bytes. A lone
 * surrogate (0xD800-0xDFFF) is written as if it were a character, three
 * bytes, as JS keeps it in its string (written back the same way). */
static size_t put_utf8(uint32_t code_point, char* out) {
  /* each byte after the first carries 6 bits under a 10xxxxxx mark */
  if(code_point < 0x80) {
    out[0] = (char)code_point;
    return 1;
  }
  if(code_point < 0x800) {
    out[0] = (char)(0xc0 | (code_point >> 6));
    out[1] = (char)(0x80 | (code_point & 0x3f));
    return 2;
  }
  if(code_point < 0x10000) {
    out[0] = (char)(0xe0 | (code_point >> 12));
    out[1] = (char)(0x80 | ((code_point >> 6) & 0x3f));
    out[2] = (char)(0x80 | (code_point & 0x3f));
    return 3;
  }
  out[0] = (char)(0xf0 | (code_point >> 18));
  out[1] = (char)(0x80 | ((code_point >> 12) & 0x3f));
  out[2] = (char)(0x80 | ((code_point >> 6) & 0x3f));
  out[3] = (char)(0x80 | (code_point & 0x3f));
  return 4;
}

/* a string after its opening quote, up to and over the closing one ->
 * its bytes in *out (malloc'd, NUL after), their count in *out_length.
 * The decoded text is never longer than the escaped one, so one buffer of
 * the rest's length holds it. Returns false on failure (error set). */
static bool read_string_bytes(reader* r, char** out, size_t* out_length) {
  char* bytes = malloc(r->length - r->at + 1);
  if(bytes == NULL) {
    fail_memory(r);
    return false;
  }
  size_t used = 0;
  while(true) {
    if(r->at >= r->length) break;
    unsigned char c = (unsigned char)r->text[r->at];
    if(c == '"') {
      r->at++;
      bytes[used] = '\0';
      *out = bytes;
      *out_length = used;
      return true;
    }
    /* JSON forbids control characters inside a string, unescaped */
    if(c < 0x20) break;
    if(c != '\\') {
      bytes[used++] = (char)c;
      r->at++;
      continue;
    }
    r->at++;
    if(r->at >= r->length) break;
    char escape = r->text[r->at++];
    switch(escape) {
      case '"':
      case '\\':
      case '/':
        bytes[used++] = escape;
        continue;
      case 'b':
        bytes[used++] = '\b';
        continue;
      case 'f':
        bytes[used++] = '\f';
        continue;
      case 'n':
        bytes[used++] = '\n';
        continue;
      case 'r':
        bytes[used++] = '\r';
        continue;
      case 't':
        bytes[used++] = '\t';
        continue;
      case 'u':
        break;
      default:
        r->at--;
        free(bytes);
        fail_here(r);
        return false;
    }
    int32_t unit = read_hex4(r);
    if(unit < 0) break;
    uint32_t code_point = (uint32_t)unit;
    /* a high surrogate followed by \u and a low one: one character above
     * 0xFFFF, made of the two halves' 10 bits each */
    bool is_high = unit >= 0xd800 && unit <= 0xdbff;
    if(is_high &&
       r->length - r->at >= 6 &&
       r->text[r->at] == '\\' &&
       r->text[r->at + 1] == 'u') {
      size_t before = r->at;
      r->at += 2;
      int32_t low = read_hex4(r);
      if(low >= 0xdc00 && low <= 0xdfff) {
        code_point = 0x10000 +
                     (((uint32_t)unit - 0xd800) << 10) +
                     ((uint32_t)low - 0xdc00);
      } else {
        /* not a low half: the lone high one alone, the \u read again */
        r->at = before;
      }
    }
    used += put_utf8(code_point, bytes + used);
  }
  free(bytes);
  fail_here(r);
  return false;
}

static qx_json* read_value(reader* r);

static qx_json* read_array(reader* r) {
  qx_json* array = new_value(QX_JSON_ARRAY);
  if(array == NULL) return fail_memory(r);
  skip_space(r);
  if(r->at < r->length && r->text[r->at] == ']') {
    r->at++;
    return array;
  }
  while(true) {
    qx_json* member = read_value(r);
    if(member == NULL) break;
    append_member(array, member);
    skip_space(r);
    if(r->at < r->length && r->text[r->at] == ',') {
      r->at++;
      continue;
    }
    if(r->at < r->length && r->text[r->at] == ']') {
      r->at++;
      return array;
    }
    fail_here(r);
    break;
  }
  qx_json_free(array);
  return NULL;
}

static qx_json* read_object(reader* r) {
  qx_json* object = new_value(QX_JSON_OBJECT);
  if(object == NULL) return fail_memory(r);
  skip_space(r);
  if(r->at < r->length && r->text[r->at] == '}') {
    r->at++;
    return object;
  }
  while(true) {
    skip_space(r);
    if(r->at >= r->length || r->text[r->at] != '"') {
      fail_here(r);
      break;
    }
    r->at++;
    char* key = NULL;
    size_t key_length = 0;
    if(read_string_bytes(r, &key, &key_length) == false) break;
    skip_space(r);
    if(r->at >= r->length || r->text[r->at] != ':') {
      free(key);
      fail_here(r);
      break;
    }
    r->at++;
    qx_json* member = read_value(r);
    if(member == NULL) {
      free(key);
      break;
    }
    /* a key given twice: the first place, the last value (JSON.parse) */
    set_member(object, key, key_length, member);
    skip_space(r);
    if(r->at < r->length && r->text[r->at] == ',') {
      r->at++;
      continue;
    }
    if(r->at < r->length && r->text[r->at] == '}') {
      r->at++;
      return object;
    }
    fail_here(r);
    break;
  }
  qx_json_free(object);
  return NULL;
}

static qx_json* read_value(reader* r) {
  skip_space(r);
  if(r->at >= r->length) return fail_here(r);
  char c = r->text[r->at];
  if(c == '{' || c == '[') {
    if(r->depth >= MAX_DEPTH) {
      ft_fail(r->error, "nested deeper than %d at byte %zu", MAX_DEPTH, r->at);
      return NULL;
    }
    r->at++;
    r->depth++;
    qx_json* value = c == '{' ? read_object(r) : read_array(r);
    r->depth--;
    return value;
  }
  if(c == '"') {
    r->at++;
    qx_json* value = new_value(QX_JSON_STRING);
    if(value == NULL) return fail_memory(r);
    if(read_string_bytes(r, &value->string, &value->string_length) == false) {
      qx_json_free(value);
      return NULL;
    }
    return value;
  }
  if(c == '-' || is_digit(c)) return read_number(r);
  if(take_word(r, "true")) return qx_json_new_bool(true);
  if(take_word(r, "false")) return qx_json_new_bool(false);
  if(take_word(r, "null")) return qx_json_new_null();
  return fail_here(r);
}

qx_json* qx_json_parse(const char* text, size_t length, ft_err* error) {
  ft_err ignored;
  reader r = {text, length, 0, 0, error != NULL ? error : &ignored};
  r.error->message[0] = '\0';
  qx_json* value = read_value(&r);
  if(value == NULL) {
    if(r.error->message[0] == '\0') ft_fail(r.error, "out of memory");
    return NULL;
  }
  skip_space(&r);
  if(r.at < r.length) {
    qx_json_free(value);
    fail_here(&r);
    return NULL;
  }
  return value;
}

/* ---- writing ---- */

/* bytes as a JSON string, quoted and escaped as JSON.stringify escapes:
 * " and \, the control characters (\b \f \n \r \t by name, the rest as
 * \u00XX), and a lone surrogate's three bytes as its \uXXXX */
static void write_string(const char* bytes, size_t length,
                         ft_text_buffer* buffer) {
  ft_append_text(buffer, "\"");
  for(size_t i = 0; i < length; i++) {
    unsigned char c = (unsigned char)bytes[i];
    /* ED A0..BF xx: UTF-8's shape for 0xD800-0xDFFF, a lone surrogate */
    if(c == 0xed &&
       i + 2 < length &&
       ((unsigned char)bytes[i + 1] & 0xe0) == 0xa0) {
      uint32_t unit = 0xd000 |
                      (((uint32_t)bytes[i + 1] & 0x3f) << 6) |
                      ((uint32_t)bytes[i + 2] & 0x3f);
      ft_append_format(buffer, "\\u%04x", (unsigned)unit);
      i += 2;
      continue;
    }
    switch(c) {
      case '"':
        ft_append_text(buffer, "\\\"");
        continue;
      case '\\':
        ft_append_text(buffer, "\\\\");
        continue;
      case '\b':
        ft_append_text(buffer, "\\b");
        continue;
      case '\f':
        ft_append_text(buffer, "\\f");
        continue;
      case '\n':
        ft_append_text(buffer, "\\n");
        continue;
      case '\r':
        ft_append_text(buffer, "\\r");
        continue;
      case '\t':
        ft_append_text(buffer, "\\t");
        continue;
    }
    if(c < 0x20) {
      ft_append_format(buffer, "\\u%04x", (unsigned)c);
    } else {
      char one[2] = {(char)c, '\0'};
      ft_append_text(buffer, one);
    }
  }
  ft_append_text(buffer, "\"");
}

void qx_json_write_string(const char* text, ft_text_buffer* buffer) {
  write_string(text, strlen(text), buffer);
}

char* qx_json_to_text(const qx_json* value) {
  /* written twice: once to count the bytes, once into a text that size */
  ft_text_buffer count = {NULL, 0, 0};
  qx_json_write(value, &count);
  char* text = malloc(count.length + 1);
  if(text == NULL) return NULL;
  ft_text_buffer fill = {text, count.length + 1, 0};
  qx_json_write(value, &fill);
  return text;
}

void qx_json_write(const qx_json* value, ft_text_buffer* buffer) {
  switch(value->type) {
    case QX_JSON_NULL:
      ft_append_text(buffer, "null");
      return;
    case QX_JSON_BOOL:
      ft_append_text(buffer, value->is_true ? "true" : "false");
      return;
    case QX_JSON_NUMBER:
      /* JSON.stringify writes what is not finite as null */
      if(isfinite(value->number) == false) {
        ft_append_text(buffer, "null");
      } else {
        /* 17 significant digits: every double reads back as itself */
        ft_append_format(buffer, "%.17g", value->number);
      }
      return;
    case QX_JSON_STRING:
      write_string(value->string, value->string_length, buffer);
      return;
    case QX_JSON_ARRAY:
      ft_append_text(buffer, "[");
      for(const qx_json* member = value->first; member != NULL;
          member = member->next) {
        qx_json_write(member, buffer);
        if(member->next != NULL) ft_append_text(buffer, ",");
      }
      ft_append_text(buffer, "]");
      return;
    case QX_JSON_OBJECT:
      ft_append_text(buffer, "{");
      for(const qx_json* member = value->first; member != NULL;
          member = member->next) {
        write_string(member->key, member->key_length, buffer);
        ft_append_text(buffer, ":");
        qx_json_write(member, buffer);
        if(member->next != NULL) ft_append_text(buffer, ",");
      }
      ft_append_text(buffer, "}");
      return;
  }
}
