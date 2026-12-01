/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_format.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_decimal.h"
#include "ft_text.h"

#define DOUBLE_SIGN_BIT 63
#define DOUBLE_FRACTION_BITS 52
#define DOUBLE_EXPONENT_FIELD_OF_INFINITY 0x7ffu
#define DEFAULT_FLOAT_PRECISION 6
#define INTEGER_DIGITS_MAX 24
#define NULL_STRING_SHORTEST_PRECISION 6

typedef enum length_modifier {
  LENGTH_INT,
  LENGTH_LONG,
  LENGTH_LONG_LONG,
  LENGTH_SIZE
} length_modifier;

typedef struct conversion {
  bool is_left_aligned;
  bool is_zero_padded;
  bool has_plus;
  bool has_space;
  bool has_alternate_form;
  int32_t width;
  bool has_precision;
  int32_t precision;
  length_modifier length;
  char letter;
} conversion;

static void put_character(ft_text_buffer* out, char character) {
  if(out->length + 1 < out->capacity) out->text[out->length] = character;
  out->length++;
}

static void put_repeated(ft_text_buffer* out, char character, size_t count) {
  for(size_t index = 0; index < count; index++) put_character(out, character);
}

static void put_text(ft_text_buffer* out, const char* text, size_t length) {
  for(size_t index = 0; index < length; index++) {
    put_character(out, text[index]);
  }
}

static char get_sign(const conversion* spec, bool is_negative) {
  if(is_negative) return '-';
  if(spec->has_plus) return '+';
  if(spec->has_space) return ' ';
  return 0;
}

static size_t put_field_start(ft_text_buffer* out, const conversion* spec,
                              const char* lead, size_t lead_length,
                              size_t zeros, size_t body_length,
                              bool may_pad_with_zeros) {
  size_t field = lead_length + zeros + body_length;
  bool is_short = spec->width > 0 && (size_t)spec->width > field;
  size_t padding = is_short ? (size_t)spec->width - field : 0;
  bool pads_with_zeros = may_pad_with_zeros &&
                         spec->is_zero_padded &&
                         spec->is_left_aligned == false;
  if(spec->is_left_aligned == false && pads_with_zeros == false) {
    put_repeated(out, ' ', padding);
  }
  put_text(out, lead, lead_length);
  if(pads_with_zeros) put_repeated(out, '0', padding);
  put_repeated(out, '0', zeros);
  return spec->is_left_aligned ? padding : 0;
}

static void put_field(ft_text_buffer* out, const conversion* spec,
                      const char* lead, size_t lead_length, size_t zeros,
                      const char* body, size_t body_length,
                      bool may_pad_with_zeros) {
  size_t trailing = put_field_start(out, spec, lead, lead_length, zeros,
                                    body_length, may_pad_with_zeros);
  put_text(out, body, body_length);
  put_repeated(out, ' ', trailing);
}

static void put_integer(ft_text_buffer* out, const conversion* spec,
                        uint64_t magnitude, char sign) {
  bool is_hex = spec->letter == 'x' || spec->letter == 'X';
  const char* symbols =
    spec->letter == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
  uint64_t base = is_hex ? 16 : 10;
  char lead[3];
  size_t lead_length = 0;
  if(sign != 0) lead[lead_length++] = sign;
  if(is_hex && spec->has_alternate_form && magnitude != 0) {
    lead[lead_length++] = '0';
    lead[lead_length++] = spec->letter;
  }
  char digits[INTEGER_DIGITS_MAX];
  size_t first = sizeof digits;
  while(magnitude > 0) {
    first--;
    digits[first] = symbols[magnitude % base];
    magnitude /= base;
  }
  size_t digit_count = sizeof digits - first;
  size_t least_digits = spec->has_precision ? (size_t)spec->precision : 1;
  size_t zeros = least_digits > digit_count ? least_digits - digit_count : 0;
  put_field(out, spec, lead, lead_length, zeros, digits + first, digit_count,
            spec->has_precision == false);
}

static void put_string(ft_text_buffer* out, const conversion* spec,
                       const char* text_or_null) {
  const char* text = text_or_null;
  if(text == NULL) {
    bool fits_the_word = spec->has_precision == false ||
                         spec->precision >= NULL_STRING_SHORTEST_PRECISION;
    text = fits_the_word ? "(null)" : "";
  }
  size_t length = 0;
  while(text[length] != '\0' &&
        (spec->has_precision == false || length < (size_t)spec->precision)) {
    length++;
  }
  put_field(out, spec, "", 0, 0, text, length, false);
}

static void put_float(ft_text_buffer* out, const conversion* spec,
                      double value) {
  uint64_t bits;
  memcpy(&bits, &value, sizeof bits);
  char sign = get_sign(spec, (bits >> DOUBLE_SIGN_BIT) != 0);
  size_t lead_length = sign != 0 ? 1 : 0;
  bool is_upper =
    spec->letter == 'F' || spec->letter == 'E' || spec->letter == 'G';
  bool is_finite =
    ((bits >> DOUBLE_FRACTION_BITS) & DOUBLE_EXPONENT_FIELD_OF_INFINITY) !=
    DOUBLE_EXPONENT_FIELD_OF_INFINITY;
  if(is_finite == false) {
    bool is_infinity = (bits << (64 - DOUBLE_FRACTION_BITS)) == 0;
    const char* word = is_infinity ? "inf" : "nan";
    if(is_upper) word = is_infinity ? "INF" : "NAN";
    put_field(out, spec, &sign, lead_length, 0, word, 3, false);
    return;
  }
  int32_t precision =
    spec->has_precision ? spec->precision : DEFAULT_FLOAT_PRECISION;
  ft_text_buffer counter = {NULL, 0, 0};
  ft_append_decimal(&counter, value, spec->letter, precision,
                    spec->has_alternate_form);
  size_t trailing =
    put_field_start(out, spec, &sign, lead_length, 0, counter.length, true);
  ft_append_decimal(out, value, spec->letter, precision,
                    spec->has_alternate_form);
  put_repeated(out, ' ', trailing);
}

static uint64_t take_integer(va_list* arguments, length_modifier length,
                             bool is_signed) {
  switch(length) {
    case LENGTH_INT:
      if(is_signed) return (uint64_t)(int64_t)va_arg(*arguments, int);
      return va_arg(*arguments, unsigned);
    case LENGTH_LONG:
      if(is_signed) return (uint64_t)(int64_t)va_arg(*arguments, long);
      return va_arg(*arguments, unsigned long);
    case LENGTH_LONG_LONG:
      if(is_signed) return (uint64_t)(int64_t)va_arg(*arguments, long long);
      return va_arg(*arguments, unsigned long long);
    case LENGTH_SIZE:
      if(is_signed) {
        return (uint64_t)(int64_t)(ptrdiff_t)va_arg(*arguments, size_t);
      }
      return va_arg(*arguments, size_t);
  }
  return 0;
}

static const char* read_flags(const char* cursor, conversion* spec) {
  for(;; cursor++) {
    switch(*cursor) {
      case '-':
        spec->is_left_aligned = true;
        break;
      case '0':
        spec->is_zero_padded = true;
        break;
      case '+':
        spec->has_plus = true;
        break;
      case ' ':
        spec->has_space = true;
        break;
      case '#':
        spec->has_alternate_form = true;
        break;
      default:
        return cursor;
    }
  }
}

static const char* read_number(const char* cursor, int32_t* number) {
  *number = 0;
  while(*cursor >= '0' && *cursor <= '9') {
    *number = *number * 10 + (*cursor - '0');
    cursor++;
  }
  return cursor;
}

static const char* read_width_and_precision(const char* cursor,
                                            va_list* arguments,
                                            conversion* spec) {
  if(*cursor == '*') {
    spec->width = va_arg(*arguments, int);
    if(spec->width < 0) {
      spec->is_left_aligned = true;
      spec->width = -spec->width;
    }
    cursor++;
  } else {
    cursor = read_number(cursor, &spec->width);
  }
  if(*cursor != '.') return cursor;
  cursor++;
  spec->has_precision = true;
  if(*cursor == '*') {
    spec->precision = va_arg(*arguments, int);
    if(spec->precision < 0) spec->has_precision = false;
    return cursor + 1;
  }
  return read_number(cursor, &spec->precision);
}

static const char* read_length(const char* cursor, length_modifier* length) {
  *length = LENGTH_INT;
  switch(*cursor) {
    case 'l':
      if(cursor[1] == 'l') {
        *length = LENGTH_LONG_LONG;
        return cursor + 2;
      }
      *length = LENGTH_LONG;
      return cursor + 1;
    case 'z':
      *length = LENGTH_SIZE;
      return cursor + 1;
    default:
      return cursor;
  }
}

static void put_conversion(ft_text_buffer* out, const conversion* spec,
                           va_list* arguments, const char* start,
                           const char* end) {
  switch(spec->letter) {
    case 'd':
    case 'i': {
      uint64_t bits = take_integer(arguments, spec->length, true);
      bool is_negative = (int64_t)bits < 0;
      uint64_t magnitude = is_negative ? 0u - bits : bits;
      put_integer(out, spec, magnitude, get_sign(spec, is_negative));
      return;
    }
    case 'u':
    case 'x':
    case 'X':
      put_integer(out, spec, take_integer(arguments, spec->length, false), 0);
      return;
    case 'c': {
      char character = (char)va_arg(*arguments, int);
      put_field(out, spec, "", 0, 0, &character, 1, false);
      return;
    }
    case 's':
      put_string(out, spec, va_arg(*arguments, const char*));
      return;
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G':
      put_float(out, spec, va_arg(*arguments, double));
      return;
    case '%':
      put_character(out, '%');
      return;
    default:
      put_text(out, start, (size_t)(end - start));
      return;
  }
}

size_t ft_format_list(char* text, size_t capacity, const char* format,
                      va_list values) {
  ft_text_buffer out = {text, capacity, 0};
  va_list arguments;
  va_copy(arguments, values);
  const char* cursor = format;
  while(*cursor != '\0') {
    if(*cursor != '%') {
      put_character(&out, *cursor);
      cursor++;
      continue;
    }
    const char* start = cursor;
    conversion spec;
    memset(&spec, 0, sizeof spec);
    cursor = read_flags(cursor + 1, &spec);
    cursor = read_width_and_precision(cursor, &arguments, &spec);
    cursor = read_length(cursor, &spec.length);
    if(*cursor == '\0') {
      put_text(&out, start, (size_t)(cursor - start));
      break;
    }
    spec.letter = *cursor;
    cursor++;
    put_conversion(&out, &spec, &arguments, start, cursor);
  }
  va_end(arguments);
  if(capacity > 0) {
    text[out.length < capacity ? out.length : capacity - 1] = '\0';
  }
  return out.length;
}

size_t ft_format(char* text, size_t capacity, const char* format, ...) {
  va_list values;
  va_start(values, format);
  size_t length = ft_format_list(text, capacity, format, values);
  va_end(values);
  return length;
}

void ft_append_format(ft_text_buffer* buffer, const char* format, ...) {
  bool has_room = buffer->text != NULL && buffer->length < buffer->capacity;
  char* end = has_room ? buffer->text + buffer->length : NULL;
  size_t room = has_room ? buffer->capacity - buffer->length : 0;
  va_list values;
  va_start(values, format);
  buffer->length += ft_format_list(end, room, format, values);
  va_end(values);
}
