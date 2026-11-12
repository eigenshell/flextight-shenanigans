/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_text: the bounded text buffer, white space and number parsing. */
#include <stdbool.h>
#include <string.h>

#include "ft_text.h"
#include "test/ftest.h"

int main(void) {
  /* the buffer keeps what fits, counts it all, and stays NUL-terminated */
  char small[6];
  ft_text_buffer buffer = {
    .text = small, .capacity = sizeof small, .length = 0};
  ft_append_text(&buffer, "abc");
  CHECK(buffer.length == 3 && strcmp(small, "abc") == 0);
  ft_append_text(&buffer, "defgh");
  CHECK(buffer.length == 8 && strcmp(small, "abcde") == 0);

  /* capacity 0 and no buffer: only counting */
  ft_text_buffer counter = {.text = NULL, .capacity = 0, .length = 0};
  ft_append_text(&counter, "hello");
  CHECK(counter.length == 5);

  /* the C locale's white space, nothing else */
  CHECK(ft_is_space(' ') && ft_is_space('\t') && ft_is_space('\r'));
  CHECK(ft_is_space('\n') && ft_is_space('\f') && ft_is_space('\v'));
  CHECK(ft_is_space('a') == false && ft_is_space('\0') == false);
  CHECK(ft_is_space((char)0xa0) == false);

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

  /* finite, trailing white space allowed, nothing else after it */
  double value = 0;
  CHECK(ft_parse_number("2.5", &value) && value == 2.5);
  CHECK(ft_parse_number("-1e-3 \t", &value) && value == -1e-3);
  CHECK(ft_parse_number(" 7", &value) && value == 7);
  CHECK(ft_parse_number("", &value) == false);
  CHECK(ft_parse_number("1.5x", &value) == false);
  CHECK(ft_parse_number("1 2", &value) == false);
  CHECK(ft_parse_number("inf", &value) == false);
  CHECK(ft_parse_number("nan", &value) == false);
  return TEST_DONE();
}
