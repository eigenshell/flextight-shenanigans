/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_format.h"
#include "ft_text.h"
#include "test/ftest.h"

static void test_buffer_keeps_what_fits_counts_all_stays_nul_terminated(void) {
  char small[6];
  ft_text_buffer buffer = {
    .text = small, .capacity = sizeof small, .length = 0};
  ft_append_text(&buffer, "abc");
  CHECK(buffer.length == 3 && strcmp(small, "abc") == 0);
  ft_append_text(&buffer, "defgh");
  CHECK(buffer.length == 8 && strcmp(small, "abcde") == 0);
}

static void test_null_buffer_with_capacity_0_only_counts(void) {
  ft_text_buffer counter = {.text = NULL, .capacity = 0, .length = 0};
  ft_append_text(&counter, "hello");
  CHECK(counter.length == 5);
}

static void test_integer_sign_int64_ends_and_cut_short(void) {
  char number[32];
  ft_text_buffer digits = {
    .text = number, .capacity = sizeof number, .length = 0};
  ft_append_integer(&digits, 0);
  ft_append_text(&digits, " ");
  ft_append_integer(&digits, -42);
  CHECK(strcmp(number, "0 -42") == 0);
  digits.length = 0;
  ft_append_integer(&digits, INT64_MIN);
  CHECK(strcmp(number, "-9223372036854775808") == 0);
  digits.length = 0;
  ft_append_integer(&digits, INT64_MAX);
  CHECK(strcmp(number, "9223372036854775807") == 0);
  char small[6];
  ft_text_buffer buffer = {
    .text = small, .capacity = sizeof small, .length = 0};
  ft_append_integer(&buffer, 1234567);
  CHECK(buffer.length == 7 && strcmp(small, "12345") == 0);
}

static void test_space_is_the_c_locale_white_space_only(void) {
  CHECK(ft_is_space(' ') && ft_is_space('\t') && ft_is_space('\r'));
  CHECK(ft_is_space('\n') && ft_is_space('\f') && ft_is_space('\v'));
  CHECK(ft_is_space('a') == false && ft_is_space('\0') == false);
  CHECK(ft_is_space((char)0xa0) == false);
}

static void test_blank_and_trim(void) {
  CHECK(ft_is_blank("") && ft_is_blank(" \t\r\n"));
  CHECK(ft_is_blank(" x ") == false);

  char padded[] = "  key = value \t\r\n";
  char* trimmed = ft_trim(padded);
  CHECK(strcmp(trimmed, "key = value") == 0 && trimmed == padded + 2);
  char empty[] = " \t ";
  CHECK(strcmp(ft_trim(empty), "") == 0);
}

static void test_number_is_finite_with_only_trailing_white_space(void) {
  double value = 0;
  CHECK(ft_parse_number("2.5", &value) && value == 2.5);
  CHECK(ft_parse_number("-1e-3 \t", &value) && value == -1e-3);
  CHECK(ft_parse_number(" 7", &value) && value == 7);
  CHECK(ft_parse_number("", &value) == false);
  CHECK(ft_parse_number("1.5x", &value) == false);
  CHECK(ft_parse_number("1 2", &value) == false);
  CHECK(ft_parse_number("inf", &value) == false);
  CHECK(ft_parse_number("nan", &value) == false);
}

static void test_film_words_exactly_and_failure_leaves_film(void) {
  ft_film film = FT_FILM_NEGATIVE;
  CHECK(ft_parse_film("slide", &film) && film == FT_FILM_SLIDE);
  CHECK(ft_parse_film("negative", &film) && film == FT_FILM_NEGATIVE);
  CHECK(ft_parse_film("Slide", &film) == false);
  CHECK(ft_parse_film("slide ", &film) == false);
  CHECK(film == FT_FILM_NEGATIVE);
}

#define FORMATTED_MAX 2048

static void check_format_double(const char* format, int precision,
                                double value) {
  char want[FORMATTED_MAX];
  char got[FORMATTED_MAX];
  int want_length = snprintf(want, sizeof want, format, precision, value);
  size_t got_length = ft_format(got, sizeof got, format, precision, value);
  bool is_same = want_length >= 0 &&
                 (size_t)want_length == got_length &&
                 strcmp(want, got) == 0;
  if(is_same == false) {
    fprintf(stderr, "%s with %d, %a: snprintf \"%s\", ft_format \"%s\"\n",
            format, precision, value, want, got);
  }
  CHECK(is_same);
}

static double get_random_double(uint64_t* state) {
  *state = *state * 6364136223846793005ull + 1442695040888963407ull;
  uint64_t bits = *state;
  double value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

static void test_format_writes_every_float_conversion_as_snprintf(void) {
  static const char* const FORMATS[] = {"%.*e",  "%.*f",   "%.*g",
                                        "%+.*e", "%08.*f", "%-12.*g|"};
  static const double EDGES[] = {0.0,
                                 -0.0,
                                 0.5,
                                 1.5,
                                 2.5,
                                 -2.5,
                                 0.125,
                                 0.375,
                                 1e-5,
                                 1e-4,
                                 9.9999996,
                                 999999.5,
                                 99999.95,
                                 123456789.0,
                                 0.1,
                                 1.0 / 3,
                                 2.0 / 3,
                                 1e21,
                                 1e22,
                                 123456.5,
                                 5e-5,
                                 0.05,
                                 0.15,
                                 0.25,
                                 1e300,
                                 -1e-300,
                                 DBL_MAX,
                                 DBL_MIN,
                                 4.9406564584124654e-324,
                                 2.2250738585072009e-308,
                                 9007199254740993.0,
                                 0.30000000000000004,
                                 INFINITY,
                                 -INFINITY,
                                 NAN,
                                 -NAN};
  for(size_t format = 0; format < sizeof FORMATS / sizeof *FORMATS; format++) {
    for(int precision = 0; precision <= 17; precision++) {
      for(size_t edge = 0; edge < sizeof EDGES / sizeof *EDGES; edge++) {
        check_format_double(FORMATS[format], precision, EDGES[edge]);
      }
    }
  }
  uint64_t state = 12345;
  for(int value_index = 0; value_index < 20000; value_index++) {
    double value = get_random_double(&state);
    int precision = value_index % 18;
    check_format_double("%.*e", precision, value);
    check_format_double("%.*g", precision, value);
    check_format_double("%.*f", precision % 6, value);
  }
  for(int value_index = 0; value_index < 20000; value_index++) {
    double value = (get_random_double(&state) > 0 ? 1 : -1) *
                   ldexp((double)(state >> 11), -(int)(state % 80));
    check_format_double("%.*g", 6, value);
    check_format_double("%.*g", 17, value);
    check_format_double("%.*f", value_index % 5, value);
  }
}

static void test_format_writes_the_conversions_libft_uses_as_snprintf(void) {
  char want[FORMATTED_MAX];
  char got[FORMATTED_MAX];
  snprintf(want, sizeof want,
           "%d %d %u %x %02x %04x %02d %c %s %.40s %.*s %zu %lu %ld %lld "
           "%llu %g %.0f %.1f %.2f %.3f %.4f %.17g %% %5d|%-5d|%+d %i %X",
           -2147483647 - 1, 42, 4294967295u, 0xbeefu, 0xau, 0x2au, 7, 'q',
           "text", "a string that is longer than forty characters, cut", 3,
           "abcdef", (size_t)123456789, 4000000000ul, -9000000000l,
           -9223372036854775807ll - 1, 18446744073709551615ull, 0.1, 2.5, 0.05,
           1.005, 2.0005, -0.00005, 0.1, 12, -3, 5, -6, 0xabcu);
  ft_format(got, sizeof got,
            "%d %d %u %x %02x %04x %02d %c %s %.40s %.*s %zu %lu %ld %lld "
            "%llu %g %.0f %.1f %.2f %.3f %.4f %.17g %% %5d|%-5d|%+d %i %X",
            -2147483647 - 1, 42, 4294967295u, 0xbeefu, 0xau, 0x2au, 7, 'q',
            "text", "a string that is longer than forty characters, cut", 3,
            "abcdef", (size_t)123456789, 4000000000ul, -9000000000l,
            -9223372036854775807ll - 1, 18446744073709551615ull, 0.1, 2.5, 0.05,
            1.005, 2.0005, -0.00005, 0.1, 12, -3, 5, -6, 0xabcu);
  CHECK(strcmp(want, got) == 0);
}

static void test_format_counts_what_does_not_fit_and_stays_nul_terminated(
  void) {
  char small[5];
  CHECK(ft_format(small, sizeof small, "%s-%d", "abc", 1234) == 8);
  CHECK(strcmp(small, "abc-") == 0);
  CHECK(ft_format(NULL, 0, "%g", 0.5) == 3);
  ft_text_buffer buffer = {
    .text = small, .capacity = sizeof small, .length = 0};
  ft_append_format(&buffer, "%u", 12u);
  ft_append_format(&buffer, "%s", "345");
  CHECK(buffer.length == 5 && strcmp(small, "1234") == 0);
}

int main(void) {
  test_buffer_keeps_what_fits_counts_all_stays_nul_terminated();
  test_null_buffer_with_capacity_0_only_counts();
  test_integer_sign_int64_ends_and_cut_short();
  test_space_is_the_c_locale_white_space_only();
  test_blank_and_trim();
  test_number_is_finite_with_only_trailing_white_space();
  test_film_words_exactly_and_failure_leaves_film();
  test_format_writes_every_float_conversion_as_snprintf();
  test_format_writes_the_conversions_libft_uses_as_snprintf();
  test_format_counts_what_does_not_fit_and_stays_nul_terminated();
  return TEST_DONE();
}
