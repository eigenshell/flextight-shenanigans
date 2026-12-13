/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_json.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "qx_text.h"
#define MAX_NESTED_ARRAYS_AND_OBJECTS 256
#define MAX_NUMBER_TEXT_BYTES 400
#define DOUBLE_ROUND_TRIP_DIGITS 17
#define JS_PLAIN_MOST_INTEGER_DIGITS 21

typedef struct reader {
  const char* text;
  size_t length;
  size_t next_byte;
  int open_arrays_and_objects;
  ft_err* first_error;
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

void qx_json_free(qx_json* value_or_null) {
  if(value_or_null == NULL) return;
  qx_json* member = value_or_null->first;
  while(member != NULL) {
    qx_json* next = member->next;
    qx_json_free(member);
    member = next;
  }
  free(value_or_null->string);
  free(value_or_null->key);
  free(value_or_null);
}

static char* copy_bytes_nul_terminated(const char* bytes, size_t length) {
  char* copy = malloc(length + 1);
  if(copy == NULL) return NULL;
  memcpy(copy, bytes, length);
  copy[length] = '\0';
  return copy;
}

static void append_member_without_key_check(qx_json* container,
                                            qx_json* value) {
  if(container->last == NULL) {
    container->first = value;
  } else {
    container->last->next = value;
  }
  container->last = value;
  container->count++;
}

qx_json* qx_json_new_copy(const qx_json* value_or_null) {
  if(value_or_null == NULL) return NULL;
  const qx_json* value = value_or_null;
  qx_json* copy = new_value(value->type);
  if(copy == NULL) return NULL;
  copy->is_true = value->is_true;
  copy->number = value->number;
  if(value->string != NULL) {
    copy->string =
      copy_bytes_nul_terminated(value->string, value->string_length);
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
      member_copy->key =
        copy_bytes_nul_terminated(member->key, member->key_length);
      member_copy->key_length = member->key_length;
      if(member_copy->key == NULL) {
        qx_json_free(member_copy);
        qx_json_free(copy);
        return NULL;
      }
    }
    append_member_without_key_check(copy, member_copy);
  }
  return copy;
}

bool qx_json_is_object(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_OBJECT;
}

static qx_json* find_member(const qx_json* object, const char* key,
                            size_t key_length, qx_json** previous_out) {
  qx_json* previous = NULL;
  for(qx_json* member = object->first; member != NULL; member = member->next) {
    if(member->key_length == key_length &&
       memcmp(member->key, key, key_length) == 0) {
      *previous_out = previous;
      return member;
    }
    previous = member;
  }
  return NULL;
}

qx_json* qx_json_get(const qx_json* object, const char* key) {
  size_t key_length = strlen(key);
  if(qx_json_is_object(object) == false) return NULL;
  qx_json* previous = NULL;
  return find_member(object, key, key_length, &previous);
}

bool qx_json_is_index_key(const qx_json* member, double* index) {
  const double LARGEST_ARRAY_INDEX = 4294967294.0;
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
  return value <= LARGEST_ARRAY_INDEX;
}

void qx_json_write_js_whole(double whole_number, ft_text_buffer* buffer) {
  const double JS_WRITES_AN_EXPONENT_FROM = 1e21;
  if(fabs(whole_number) < JS_WRITES_AN_EXPONENT_FROM) {
    ft_append_format(buffer, "%.0f", whole_number);
    return;
  }
  for(int digits = 1; digits <= DOUBLE_ROUND_TRIP_DIGITS; digits++) {
    char text[32];
    ft_text_buffer try_buffer = {text, sizeof text, 0};
    ft_append_format(&try_buffer, "%.*g", digits, whole_number);
    if(strtod(text, NULL) == whole_number ||
       digits == DOUBLE_ROUND_TRIP_DIGITS) {
      ft_append_text(buffer, text);
      return;
    }
  }
}

void qx_json_write_js_number(double number, ft_text_buffer* buffer) {
  if(isnan(number)) {
    ft_append_text(buffer, "NaN");
    return;
  }
  if(isinf(number)) {
    ft_append_text(buffer, number < 0 ? "-Infinity" : "Infinity");
    return;
  }
  if(number == 0) {
    ft_append_text(buffer, "0");
    return;
  }
  if(number < 0) {
    ft_append_text(buffer, "-");
    number = -number;
  }
  char shortest_scientific[32];
  for(int32_t precision = 0; precision < DOUBLE_ROUND_TRIP_DIGITS;
      precision++) {
    ft_text_buffer attempt = {shortest_scientific, sizeof shortest_scientific,
                              0};
    ft_append_format(&attempt, "%.*e", (int)precision, number);
    if(strtod(shortest_scientific, NULL) == number) break;
  }
  char digits[DOUBLE_ROUND_TRIP_DIGITS + 1];
  int32_t count = 0;
  const char* at = shortest_scientific;
  for(; *at != 'e'; at++) {
    if(*at != '.') digits[count++] = *at;
  }
  digits[count] = 0;
  int32_t digits_before_point = (int32_t)strtol(at + 1, NULL, 10) + 1;
  if(count <= digits_before_point &&
     digits_before_point <= JS_PLAIN_MOST_INTEGER_DIGITS) {
    ft_append_text(buffer, digits);
    for(int32_t i = count; i < digits_before_point; i++)
      ft_append_text(buffer, "0");
  } else if(0 < digits_before_point &&
            digits_before_point <= JS_PLAIN_MOST_INTEGER_DIGITS) {
    ft_append_format(buffer, "%.*s.%s", (int)digits_before_point, digits,
                     digits + digits_before_point);
  } else if(digits_before_point > -6 && digits_before_point <= 0) {
    ft_append_text(buffer, "0.");
    for(int32_t i = digits_before_point; i < 0; i++)
      ft_append_text(buffer, "0");
    ft_append_text(buffer, digits);
  } else {
    ft_append_format(buffer, "%c", digits[0]);
    if(count > 1) ft_append_format(buffer, ".%s", digits + 1);
    ft_append_format(buffer, "e%c%d", digits_before_point - 1 >= 0 ? '+' : '-',
                     (int)abs(digits_before_point - 1));
  }
}

void qx_json_write_js_text(const qx_json* value_or_null_for_undefined,
                           ft_text_buffer* buffer) {
  const qx_json* value = value_or_null_for_undefined;
  if(value == NULL) {
    ft_append_text(buffer, "undefined");
  } else if(value->type == QX_JSON_STRING) {
    ft_append_text(buffer, value->string);
  } else if(value->type == QX_JSON_NUMBER) {
    qx_json_write_js_number(value->number, buffer);
  } else {
    qx_json_write(value, buffer);
  }
}

bool qx_json_is_js_truthy(const qx_json* value_or_null_for_undefined) {
  const qx_json* value = value_or_null_for_undefined;
  if(value == NULL) return false;
  switch(value->type) {
    case QX_JSON_NULL:
      return false;
    case QX_JSON_BOOL:
      return value->is_true;
    case QX_JSON_NUMBER:
      return value->number != 0 && isnan(value->number) == false;
    case QX_JSON_STRING:
      return value->string_length > 0;
    case QX_JSON_ARRAY:
    case QX_JSON_OBJECT:
      return true;
  }
  return false;
}

bool qx_json_string_is(const qx_json* value, const char* text) {
  if(value == NULL || value->type != QX_JSON_STRING) return false;
  size_t length = strlen(text);
  return value->string_length == length &&
         memcmp(value->string, text, length) == 0;
}

static int assign_member(qx_json* object, char* owned_key, size_t key_length,
                         qx_json* value) {
  qx_json* previous = NULL;
  qx_json* member = find_member(object, owned_key, key_length, &previous);
  value->key = owned_key;
  value->key_length = key_length;
  if(member == NULL) {
    append_member_without_key_check(object, value);
    return 0;
  }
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

int qx_json_set(qx_json* object, const char* key, qx_json* owned_value) {
  qx_json* value = owned_value;
  if(value == NULL) return -1;
  size_t key_length = strlen(key);
  char* key_copy = copy_bytes_nul_terminated(key, key_length);
  if(qx_json_is_object(object) == false || key_copy == NULL) {
    free(key_copy);
    qx_json_free(value);
    return -1;
  }
  return assign_member(object, key_copy, key_length, value);
}

void qx_json_remove(qx_json* object, const char* key) {
  if(qx_json_is_object(object) == false) return;
  qx_json* previous = NULL;
  qx_json* member = find_member(object, key, strlen(key), &previous);
  if(member == NULL) return;
  if(previous == NULL) {
    object->first = member->next;
  } else {
    previous->next = member->next;
  }
  if(object->last == member) object->last = previous;
  object->count--;
  member->next = NULL;
  qx_json_free(member);
}

int qx_json_rename_in_place(qx_json* object, const char* old_key,
                            const char* new_key) {
  qx_json* member = qx_json_get(object, old_key);
  if(member == NULL || strcmp(old_key, new_key) == 0) return 0;
  size_t new_key_length = strlen(new_key);
  char* new_key_copy = copy_bytes_nul_terminated(new_key, new_key_length);
  if(new_key_copy == NULL) return -1;
  qx_json_remove(object, new_key);
  free(member->key);
  member->key = new_key_copy;
  member->key_length = new_key_length;
  return 0;
}

static bool has_failed(const reader* r) {
  return r->first_error->message[0] != '\0';
}

static qx_json* fail_at_next_byte(reader* r) {
  if(has_failed(r)) return NULL;
  if(r->next_byte >= r->length) {
    ft_fail(r->first_error, "unexpected end of the text at byte %zu",
            r->next_byte);
    return NULL;
  }
  unsigned char found = (unsigned char)r->text[r->next_byte];
  if(found >= 0x20 && found < 0x7f) {
    ft_fail(r->first_error, "unexpected '%c' at byte %zu", found, r->next_byte);
  } else {
    ft_fail(r->first_error, "unexpected byte 0x%02x at byte %zu", found,
            r->next_byte);
  }
  return NULL;
}

static qx_json* fail_memory(reader* r) {
  if(has_failed(r) == false) ft_fail(r->first_error, "out of memory");
  return NULL;
}

static void skip_white_space(reader* r) {
  while(r->next_byte < r->length) {
    char c = r->text[r->next_byte];
    if(c != ' ' && c != '\t' && c != '\n' && c != '\r') return;
    r->next_byte++;
  }
}

static bool step_over_word(reader* r, const char* word) {
  size_t length = strlen(word);
  if(r->length - r->next_byte < length) return false;
  if(memcmp(r->text + r->next_byte, word, length) != 0) return false;
  r->next_byte += length;
  return true;
}

static bool step_over_byte(reader* r, char byte) {
  if(r->next_byte >= r->length || r->text[r->next_byte] != byte) return false;
  r->next_byte++;
  return true;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_control_character(unsigned char c) { return c < 0x20; }

static bool step_over_digits(reader* r) {
  size_t start = r->next_byte;
  while(r->next_byte < r->length && is_digit(r->text[r->next_byte]))
    r->next_byte++;
  return r->next_byte > start;
}

static qx_json* read_number(reader* r) {
  size_t start = r->next_byte;
  step_over_byte(r, '-');
  if(step_over_byte(r, '0') == false && step_over_digits(r) == false)
    return fail_at_next_byte(r);
  if(step_over_byte(r, '.') && step_over_digits(r) == false)
    return fail_at_next_byte(r);
  if(step_over_byte(r, 'e') || step_over_byte(r, 'E')) {
    if(step_over_byte(r, '+') == false) step_over_byte(r, '-');
    if(step_over_digits(r) == false) return fail_at_next_byte(r);
  }
  size_t length = r->next_byte - start;
  if(length >= MAX_NUMBER_TEXT_BYTES) {
    ft_fail(r->first_error, "a number of %zu characters at byte %zu", length,
            start);
    return NULL;
  }
  char nul_terminated_number_text[MAX_NUMBER_TEXT_BYTES];
  memcpy(nul_terminated_number_text, r->text + start, length);
  nul_terminated_number_text[length] = '\0';
  qx_json* value = new_value(QX_JSON_NUMBER);
  if(value == NULL) return fail_memory(r);
  value->number = strtod(nul_terminated_number_text, NULL);
  return value;
}

static int hex_digit_value_or_minus_one(char c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static int32_t read_four_hex_digits_or_minus_one(reader* r) {
  if(r->length - r->next_byte < 4) return -1;
  int32_t value = 0;
  for(int i = 0; i < 4; i++) {
    int digit = hex_digit_value_or_minus_one(r->text[r->next_byte + (size_t)i]);
    if(digit < 0) return -1;
    value = value * 16 + digit;
  }
  r->next_byte += 4;
  return value;
}

static char utf8_continuation_byte_of_low_6_bits(uint32_t bits) {
  return (char)(0x80 | (bits & 0x3f));
}

static size_t write_utf8_returning_byte_count(uint32_t code_point,
                                              char out[4]) {
  if(code_point < 0x80) {
    out[0] = (char)code_point;
    return 1;
  }
  if(code_point < 0x800) {
    out[0] = (char)(0xc0 | (code_point >> 6));
    out[1] = utf8_continuation_byte_of_low_6_bits(code_point);
    return 2;
  }
  if(code_point < 0x10000) {
    out[0] = (char)(0xe0 | (code_point >> 12));
    out[1] = utf8_continuation_byte_of_low_6_bits(code_point >> 6);
    out[2] = utf8_continuation_byte_of_low_6_bits(code_point);
    return 3;
  }
  out[0] = (char)(0xf0 | (code_point >> 18));
  out[1] = utf8_continuation_byte_of_low_6_bits(code_point >> 12);
  out[2] = utf8_continuation_byte_of_low_6_bits(code_point >> 6);
  out[3] = utf8_continuation_byte_of_low_6_bits(code_point);
  return 4;
}

static bool is_high_surrogate(int32_t unit) {
  return unit >= 0xd800 && unit <= 0xdbff;
}

static bool is_low_surrogate(int32_t unit) {
  return unit >= 0xdc00 && unit <= 0xdfff;
}

static uint32_t code_point_from_surrogate_pair(int32_t high, int32_t low) {
  return 0x10000 + (((uint32_t)high - 0xd800) << 10) + ((uint32_t)low - 0xdc00);
}

static bool read_string_after_opening_quote(reader* r, char** bytes_out,
                                            size_t* byte_count_out) {
  size_t decoded_never_longer_than_escaped_rest = r->length - r->next_byte;
  char* bytes = malloc(decoded_never_longer_than_escaped_rest + 1);
  if(bytes == NULL) {
    fail_memory(r);
    return false;
  }
  size_t used = 0;
  while(true) {
    if(r->next_byte >= r->length) break;
    unsigned char c = (unsigned char)r->text[r->next_byte];
    if(c == '"') {
      r->next_byte++;
      bytes[used] = '\0';
      *bytes_out = bytes;
      *byte_count_out = used;
      return true;
    }
    if(is_control_character(c)) break;
    if(c != '\\') {
      bytes[used++] = (char)c;
      r->next_byte++;
      continue;
    }
    r->next_byte++;
    if(r->next_byte >= r->length) break;
    char escape = r->text[r->next_byte++];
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
        r->next_byte--;
        free(bytes);
        fail_at_next_byte(r);
        return false;
    }
    int32_t unit = read_four_hex_digits_or_minus_one(r);
    if(unit < 0) break;
    uint32_t code_point = (uint32_t)unit;
    if(is_high_surrogate(unit) &&
       r->length - r->next_byte >= 6 &&
       r->text[r->next_byte] == '\\' &&
       r->text[r->next_byte + 1] == 'u') {
      size_t before = r->next_byte;
      r->next_byte += 2;
      int32_t low = read_four_hex_digits_or_minus_one(r);
      if(is_low_surrogate(low)) {
        code_point = code_point_from_surrogate_pair(unit, low);
      } else {
        r->next_byte = before;
      }
    }
    used += write_utf8_returning_byte_count(code_point, bytes + used);
  }
  free(bytes);
  fail_at_next_byte(r);
  return false;
}

static qx_json* read_value(reader* r);

static qx_json* read_array(reader* r) {
  qx_json* array = new_value(QX_JSON_ARRAY);
  if(array == NULL) return fail_memory(r);
  skip_white_space(r);
  if(step_over_byte(r, ']')) return array;
  while(true) {
    qx_json* member = read_value(r);
    if(member == NULL) break;
    append_member_without_key_check(array, member);
    skip_white_space(r);
    if(step_over_byte(r, ',')) continue;
    if(step_over_byte(r, ']')) return array;
    fail_at_next_byte(r);
    break;
  }
  qx_json_free(array);
  return NULL;
}

static qx_json* read_object(reader* r) {
  qx_json* object = new_value(QX_JSON_OBJECT);
  if(object == NULL) return fail_memory(r);
  skip_white_space(r);
  if(step_over_byte(r, '}')) return object;
  while(true) {
    skip_white_space(r);
    if(step_over_byte(r, '"') == false) {
      fail_at_next_byte(r);
      break;
    }
    char* key = NULL;
    size_t key_length = 0;
    if(read_string_after_opening_quote(r, &key, &key_length) == false) break;
    skip_white_space(r);
    if(step_over_byte(r, ':') == false) {
      free(key);
      fail_at_next_byte(r);
      break;
    }
    qx_json* member = read_value(r);
    if(member == NULL) {
      free(key);
      break;
    }
    assign_member(object, key, key_length, member);
    skip_white_space(r);
    if(step_over_byte(r, ',')) continue;
    if(step_over_byte(r, '}')) return object;
    fail_at_next_byte(r);
    break;
  }
  qx_json_free(object);
  return NULL;
}

static qx_json* read_value(reader* r) {
  skip_white_space(r);
  if(r->next_byte >= r->length) return fail_at_next_byte(r);
  char c = r->text[r->next_byte];
  if(c == '{' || c == '[') {
    if(r->open_arrays_and_objects >= MAX_NESTED_ARRAYS_AND_OBJECTS) {
      ft_fail(r->first_error, "nested deeper than %d at byte %zu",
              MAX_NESTED_ARRAYS_AND_OBJECTS, r->next_byte);
      return NULL;
    }
    r->next_byte++;
    r->open_arrays_and_objects++;
    qx_json* value = c == '{' ? read_object(r) : read_array(r);
    r->open_arrays_and_objects--;
    return value;
  }
  if(c == '"') {
    r->next_byte++;
    qx_json* value = new_value(QX_JSON_STRING);
    if(value == NULL) return fail_memory(r);
    if(read_string_after_opening_quote(r, &value->string,
                                       &value->string_length) == false) {
      qx_json_free(value);
      return NULL;
    }
    return value;
  }
  if(c == '-' || is_digit(c)) return read_number(r);
  if(step_over_word(r, "true")) return qx_json_new_bool(true);
  if(step_over_word(r, "false")) return qx_json_new_bool(false);
  if(step_over_word(r, "null")) return qx_json_new_null();
  return fail_at_next_byte(r);
}

qx_json* qx_json_parse(const char* text, size_t length, ft_err* error) {
  ft_err ignored;
  reader r = {text, length, 0, 0, error != NULL ? error : &ignored};
  r.first_error->message[0] = '\0';
  qx_json* value = read_value(&r);
  if(value == NULL) return fail_memory(&r);
  skip_white_space(&r);
  if(r.next_byte < r.length) {
    qx_json_free(value);
    fail_at_next_byte(&r);
    return NULL;
  }
  return value;
}

static bool starts_utf8_encoded_surrogate(const char* bytes, size_t i,
                                          size_t length) {
  return (unsigned char)bytes[i] == 0xed &&
         i + 2 < length &&
         ((unsigned char)bytes[i + 1] & 0xe0) == 0xa0;
}

static uint32_t surrogate_of_utf8_encoding(const char* three_bytes) {
  return 0xd000 |
         (((uint32_t)three_bytes[1] & 0x3f) << 6) |
         ((uint32_t)three_bytes[2] & 0x3f);
}

void qx_json_write_string_bytes(const char* bytes, size_t length,
                                ft_text_buffer* buffer) {
  ft_append_text(buffer, "\"");
  for(size_t i = 0; i < length; i++) {
    unsigned char c = (unsigned char)bytes[i];
    if(starts_utf8_encoded_surrogate(bytes, i, length)) {
      uint32_t unit = surrogate_of_utf8_encoding(bytes + i);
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
    if(is_control_character(c)) {
      ft_append_format(buffer, "\\u%04x", (unsigned)c);
    } else {
      char one[2] = {(char)c, '\0'};
      ft_append_text(buffer, one);
    }
  }
  ft_append_text(buffer, "\"");
}

void qx_json_write_string(const char* text, ft_text_buffer* buffer) {
  qx_json_write_string_bytes(text, strlen(text), buffer);
}

static int32_t write_json(const void* context, ft_text_buffer* buffer,
                          ft_err* error) {
  (void)error;
  qx_json_write(context, buffer);
  return 0;
}

char* qx_json_to_text(const qx_json* value) {
  return qx_write_into_new_text(write_json, value, NULL);
}

void qx_json_write_number(double number, ft_text_buffer* buffer) {
  if(isfinite(number) == false) {
    ft_append_text(buffer, "null");
  } else {
    ft_append_format(buffer, "%.*g", DOUBLE_ROUND_TRIP_DIGITS, number);
  }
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
      qx_json_write_number(value->number, buffer);
      return;
    case QX_JSON_STRING:
      qx_json_write_string_bytes(value->string, value->string_length, buffer);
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
        qx_json_write_string_bytes(member->key, member->key_length, buffer);
        ft_append_text(buffer, ":");
        qx_json_write(member, buffer);
        if(member->next != NULL) ft_append_text(buffer, ",");
      }
      ft_append_text(buffer, "}");
      return;
  }
}

char* qx_json_run_call(const char* const* call_names, size_t call_count,
                       const char* unknown_call_words, const char* call_name,
                       const char* json, size_t json_bytes,
                       qx_write_function* write_call, ft_err* error_or_null) {
  ft_err* error = error_or_null;
  if(error != NULL) error->message[0] = 0;
  size_t kind = 0;
  while(kind < call_count && strcmp(call_names[kind], call_name) != 0) kind++;
  if(kind == call_count) {
    ft_fail(error, "no %s %s", unknown_call_words, call_name);
    return NULL;
  }
  qx_json* in = qx_json_parse(json, json_bytes, error);
  if(in == NULL) return NULL;
  qx_json_call run = {kind, in};
  char* said = qx_write_into_new_text(write_call, &run, error);
  if(said == NULL && error != NULL && error->message[0] == 0)
    ft_fail(error, "out of memory");
  qx_json_free(in);
  return said;
}
