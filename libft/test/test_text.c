/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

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

static void test_blank_trim_and_find_character(void) {
  CHECK(ft_is_blank("") && ft_is_blank(" \t\r\n"));
  CHECK(ft_is_blank(" x ") == false);

  char padded[] = "  key = value \t\r\n";
  char* trimmed = ft_trim(padded);
  CHECK(strcmp(trimmed, "key = value") == 0 && trimmed == padded + 2);
  char empty[] = " \t ";
  CHECK(strcmp(ft_trim(empty), "") == 0);

  char line[] = "a=b#c";
  CHECK(ft_find_character(line, '=') == line + 1);
  CHECK(ft_find_character(line, '#') == line + 3);
  CHECK(ft_find_character(line, '!') == NULL);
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

int main(void) {
  test_buffer_keeps_what_fits_counts_all_stays_nul_terminated();
  test_null_buffer_with_capacity_0_only_counts();
  test_integer_sign_int64_ends_and_cut_short();
  test_space_is_the_c_locale_white_space_only();
  test_blank_trim_and_find_character();
  test_number_is_finite_with_only_trailing_white_space();
  test_film_words_exactly_and_failure_leaves_film();
  return TEST_DONE();
}
