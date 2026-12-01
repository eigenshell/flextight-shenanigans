/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_decimal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_text.h"

#define DECIMAL_LIMB_BASE 1000000000u
#define DECIMAL_LIMB_DIGITS 9
#define DOUBLE_DECIMAL_LIMBS_MAX 90
#define DOUBLE_FRACTION_BITS 52
#define DOUBLE_EXPONENT_FIELD_MASK 0x7ffu
#define DOUBLE_EXPONENT_BIAS_OF_INTEGER_MANTISSA 1075
#define DOUBLE_SUBNORMAL_BINARY_EXPONENT -1074
#define DOUBLING_STEP_BITS 29
#define FIVE_POWER_STEP 12
#define FIVE_TO_THE_POWER_STEP 244140625u
#define LOWEST_FIXED_G_EXPONENT -4

typedef struct decimal {
  uint32_t limbs[DOUBLE_DECIMAL_LIMBS_MAX];
  uint32_t limb_count;
  int32_t top_limb_digits;
  int32_t digit_count;
  int32_t first_position;
} decimal;

typedef struct rounded {
  const decimal* exact;
  int32_t first_position;
  bool is_carried_out;
  bool is_rounded_up;
  int32_t raised_index;
} rounded;

static const uint32_t POWERS_OF_TEN[DECIMAL_LIMB_DIGITS + 1] = {
  1u,      10u,      100u,      1000u,      10000u,
  100000u, 1000000u, 10000000u, 100000000u, 1000000000u};

static void put_character(ft_text_buffer* buffer, char character) {
  if(buffer->length + 1 < buffer->capacity) {
    buffer->text[buffer->length] = character;
  }
  buffer->length++;
}

static void multiply_decimal(decimal* number, uint32_t factor) {
  uint64_t carry = 0;
  for(uint32_t index = 0; index < number->limb_count; index++) {
    uint64_t product = (uint64_t)number->limbs[index] * factor + carry;
    number->limbs[index] = (uint32_t)(product % DECIMAL_LIMB_BASE);
    carry = product / DECIMAL_LIMB_BASE;
  }
  while(carry > 0 && number->limb_count < DOUBLE_DECIMAL_LIMBS_MAX) {
    number->limbs[number->limb_count] = (uint32_t)(carry % DECIMAL_LIMB_BASE);
    number->limb_count++;
    carry /= DECIMAL_LIMB_BASE;
  }
}

static void set_decimal_exactly(decimal* number, uint64_t mantissa,
                                int32_t binary_exponent) {
  while(mantissa > 0 && (mantissa & 1) == 0 && binary_exponent < 0) {
    mantissa >>= 1;
    binary_exponent++;
  }
  number->limbs[0] = (uint32_t)(mantissa % DECIMAL_LIMB_BASE);
  number->limbs[1] = (uint32_t)(mantissa / DECIMAL_LIMB_BASE);
  number->limb_count = number->limbs[1] > 0 ? 2 : 1;
  int32_t decimal_shift = 0;
  if(binary_exponent >= 0) {
    for(int32_t bits_left = binary_exponent; bits_left > 0;
        bits_left -= DOUBLING_STEP_BITS) {
      int32_t bits =
        bits_left < DOUBLING_STEP_BITS ? bits_left : DOUBLING_STEP_BITS;
      multiply_decimal(number, 1u << bits);
    }
  } else {
    for(int32_t fives_left = -binary_exponent; fives_left > 0;
        fives_left -= FIVE_POWER_STEP) {
      uint32_t factor = FIVE_TO_THE_POWER_STEP;
      if(fives_left < FIVE_POWER_STEP) {
        factor = 1;
        for(int32_t five = 0; five < fives_left; five++) factor *= 5;
      }
      multiply_decimal(number, factor);
    }
    decimal_shift = binary_exponent;
  }
  uint32_t top = number->limbs[number->limb_count - 1];
  number->top_limb_digits = 1;
  while(number->top_limb_digits < DECIMAL_LIMB_DIGITS &&
        top >= POWERS_OF_TEN[number->top_limb_digits]) {
    number->top_limb_digits++;
  }
  number->digit_count = number->top_limb_digits +
                        DECIMAL_LIMB_DIGITS * (int32_t)(number->limb_count - 1);
  number->first_position = number->digit_count - 1 + decimal_shift;
  if(mantissa == 0) number->first_position = 0;
}

static uint32_t get_digit(const decimal* number, int32_t index) {
  if(index < 0 || index >= number->digit_count) return 0;
  int32_t from_the_end = number->digit_count - 1 - index;
  uint32_t limb = number->limbs[from_the_end / DECIMAL_LIMB_DIGITS];
  return limb / POWERS_OF_TEN[from_the_end % DECIMAL_LIMB_DIGITS] % 10;
}

static rounded round_decimal(const decimal* exact, int32_t last_position) {
  rounded number = {exact, exact->first_position, false, false, -1};
  int32_t kept_digits = exact->first_position - last_position + 1;
  if(kept_digits < 0) return number;
  uint32_t rounding_digit = get_digit(exact, kept_digits);
  bool has_more_after = false;
  for(int32_t index = kept_digits + 1;
      index < exact->digit_count && has_more_after == false; index++) {
    has_more_after = get_digit(exact, index) != 0;
  }
  uint32_t last_kept_digit = get_digit(exact, kept_digits - 1);
  bool is_up =
    rounding_digit > 5 ||
    (rounding_digit == 5 && (has_more_after || last_kept_digit % 2 == 1));
  if(is_up == false) return number;
  int32_t raised_index = kept_digits - 1;
  while(raised_index >= 0 && get_digit(exact, raised_index) == 9) {
    raised_index--;
  }
  number.is_carried_out = raised_index < 0;
  number.is_rounded_up = raised_index >= 0;
  number.raised_index = raised_index;
  if(number.is_carried_out) number.first_position++;
  return number;
}

static char get_rounded_digit(const rounded* number, int32_t position) {
  if(number->is_carried_out) {
    return position == number->first_position ? '1' : '0';
  }
  int32_t index = number->exact->first_position - position;
  uint32_t digit = get_digit(number->exact, index);
  if(number->is_rounded_up && index == number->raised_index) digit++;
  if(number->is_rounded_up && index > number->raised_index) digit = 0;
  return (char)('0' + digit);
}

static void put_rounded(ft_text_buffer* buffer, const rounded* number,
                        int32_t point_position, int32_t last_position,
                        bool has_alternate_form, bool strips_zeros) {
  int32_t first_shown = number->first_position;
  if(first_shown < point_position) first_shown = point_position;
  int32_t last_shown = last_position;
  while(strips_zeros &&
        last_shown < point_position &&
        get_rounded_digit(number, last_shown) == '0') {
    last_shown++;
  }
  bool has_point = last_shown < point_position || has_alternate_form;
  for(int32_t position = first_shown; position >= last_shown; position--) {
    put_character(buffer, get_rounded_digit(number, position));
    if(position == point_position && has_point) put_character(buffer, '.');
  }
}

static void put_exponent(ft_text_buffer* buffer, int32_t exponent,
                         char letter) {
  put_character(buffer, letter);
  put_character(buffer, exponent < 0 ? '-' : '+');
  uint32_t magnitude = (uint32_t)(exponent < 0 ? -exponent : exponent);
  if(magnitude >= 100) put_character(buffer, (char)('0' + magnitude / 100));
  put_character(buffer, (char)('0' + magnitude / 10 % 10));
  put_character(buffer, (char)('0' + magnitude % 10));
}

static void put_scientific(ft_text_buffer* buffer, const decimal* exact,
                           int32_t precision, bool has_alternate_form,
                           bool strips_zeros, char exponent_letter) {
  rounded number = round_decimal(exact, exact->first_position - precision);
  int32_t first = number.first_position;
  put_rounded(buffer, &number, first, first - precision, has_alternate_form,
              strips_zeros);
  put_exponent(buffer, first, exponent_letter);
}

static void put_fixed(ft_text_buffer* buffer, const decimal* exact,
                      int32_t precision, bool has_alternate_form,
                      bool strips_zeros) {
  rounded number = round_decimal(exact, -precision);
  put_rounded(buffer, &number, 0, -precision, has_alternate_form, strips_zeros);
}

void ft_append_decimal(ft_text_buffer* buffer, double finite_value,
                       char printf_letter, int32_t precision,
                       bool has_alternate_form) {
  uint64_t bits;
  memcpy(&bits, &finite_value, sizeof bits);
  uint32_t exponent_field =
    (uint32_t)(bits >> DOUBLE_FRACTION_BITS) & DOUBLE_EXPONENT_FIELD_MASK;
  uint64_t mantissa = bits & ((1ull << DOUBLE_FRACTION_BITS) - 1);
  int32_t binary_exponent = DOUBLE_SUBNORMAL_BINARY_EXPONENT;
  if(exponent_field != 0) {
    mantissa |= 1ull << DOUBLE_FRACTION_BITS;
    binary_exponent =
      (int32_t)exponent_field - DOUBLE_EXPONENT_BIAS_OF_INTEGER_MANTISSA;
  }
  decimal exact;
  set_decimal_exactly(&exact, mantissa, binary_exponent);
  bool is_upper = printf_letter == 'E' || printf_letter == 'G';
  char exponent_letter = is_upper ? 'E' : 'e';
  int32_t significant = precision == 0 ? 1 : precision;
  int32_t exponent =
    round_decimal(&exact, exact.first_position - (significant - 1))
      .first_position;
  bool is_fixed_g =
    exponent >= LOWEST_FIXED_G_EXPONENT && exponent < significant;
  switch(printf_letter) {
    case 'f':
    case 'F':
      put_fixed(buffer, &exact, precision, has_alternate_form, false);
      break;
    case 'e':
    case 'E':
      put_scientific(buffer, &exact, precision, has_alternate_form, false,
                     exponent_letter);
      break;
    default:
      if(is_fixed_g) {
        put_fixed(buffer, &exact, significant - 1 - exponent,
                  has_alternate_form, has_alternate_form == false);
      } else {
        put_scientific(buffer, &exact, significant - 1, has_alternate_form,
                       has_alternate_form == false, exponent_letter);
      }
      break;
  }
  if(buffer->capacity > 0) {
    size_t end =
      buffer->length < buffer->capacity ? buffer->length : buffer->capacity - 1;
    buffer->text[end] = '\0';
  }
}
