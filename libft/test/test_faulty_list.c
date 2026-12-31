/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <string.h>

#include "ft_faulty_list.h"
#include "test/ftest.h"

#define THIS_SCANNER "AB12345678"
#define ANOTHER_SCANNER "ZZ00000001"

static ft_faulty_list_text g_changed;
static ft_err g_error;

static int32_t change(const char* text, const char* connected,
                      ft_faulty_list_action action, int32_t ccd_pixel,
                      uint8_t channel_bits) {
  ft_faulty_list_change change = {action, ccd_pixel, channel_bits};
  return ft_change_faulty_list(text, strlen(text), connected, &change,
                               &g_changed, &g_error);
}

static bool becomes(const char* expected) {
  if(strcmp(g_changed.text, expected) == 0) return true;
  fprintf(stderr, "became:\n%s", g_changed.text);
  return false;
}

static ft_faulty_list parse(const char* text) {
  ft_faulty_list list;
  CHECK(ft_parse_faulty_list(text, strlen(text), &list, &g_error) == 0);
  return list;
}

static void test_the_marks_are_comments_to_the_older_parser(void) {
  static const char text[] = "2709 g\n# ignored 2803 r\n# scanner AB12345678\n";
  ft_defects defects;
  CHECK(ft_parse_defects(text, strlen(text), &defects, &g_error) == 0);
  CHECK(defects.count == 1 && defects.ccd_pixel[0] == 2709);
  ft_faulty_list list = parse(text);
  CHECK(list.added.count == 1 && list.ignored.count == 1);
  CHECK(list.ignored.ccd_pixel[0] == 2803);
  CHECK(list.ignored.channel_bits[0] == FT_DEFECT_RED);
  CHECK(strcmp(list.scanner_id_or_empty, THIS_SCANNER) == 0);
}

static void test_a_comment_that_only_looks_like_a_mark_is_a_comment(void) {
  ft_faulty_list list = parse(
    "# scanner AB1234\n# scanner AB123456789\n# ignored pixels follow\n"
    "# ignored\n");
  CHECK(list.scanner_id_or_empty[0] == '\0');
  CHECK(list.added.count == 0 && list.ignored.count == 0);
}

static void test_a_pixel_is_added_and_the_list_named_after_the_scanner(void) {
  CHECK(change("", THIS_SCANNER, FT_FAULTY_LIST_ADD, 2709, FT_DEFECT_GREEN) ==
        0);
  CHECK(becomes("2709 g\n# scanner AB12345678\n"));
  CHECK(change("2709 g", "", FT_FAULTY_LIST_ADD, 4630,
               FT_DEFECT_RED | FT_DEFECT_BLUE) == 0);
  CHECK(becomes("2709 g\n4630 rb\n"));
}

static void test_adding_what_is_there_adds_only_the_missing_channels(void) {
  CHECK(change("2709 g\n", "", FT_FAULTY_LIST_ADD, 2709, FT_DEFECT_GREEN) == 0);
  CHECK(becomes("2709 g\n"));
  CHECK(change("2709 g\n", "", FT_FAULTY_LIST_ADD, 2709, FT_DEFECT_ALL) == 0);
  CHECK(becomes("2709 g\n2709 rb\n"));
}

static void test_removing_keeps_the_other_pixels_channels_and_comments(void) {
  static const char text[] =
    "# mine\n2709 g # seen in the sky\n4630\n4630 r # twice\n";
  CHECK(change(text, "", FT_FAULTY_LIST_REMOVE, 4630, FT_DEFECT_RED) == 0);
  CHECK(becomes("# mine\n2709 g # seen in the sky\n4630 gb\n"));
  CHECK(change(text, "", FT_FAULTY_LIST_REMOVE, 2709, FT_DEFECT_ALL) == 0);
  CHECK(becomes("# mine\n4630\n4630 r # twice\n"));
  CHECK(change("2710 g # two\n", "", FT_FAULTY_LIST_ADD, 9, 1) == -1);
}

static void test_the_last_pixel_removed_leaves_no_scanner(void) {
  CHECK(change("2709 g\n# scanner AB12345678\n", THIS_SCANNER,
               FT_FAULTY_LIST_REMOVE, 2709, FT_DEFECT_ALL) == 0);
  CHECK(becomes(""));
}

static void test_an_ignored_pixel_is_kept_until_it_is_added(void) {
  CHECK(change("2709 g\n", THIS_SCANNER, FT_FAULTY_LIST_IGNORE, 2803,
               FT_DEFECT_RED) == 0);
  CHECK(becomes("2709 g\n# ignored 2803 r\n# scanner AB12345678\n"));
  CHECK(change("# ignored 2803 r\n", "", FT_FAULTY_LIST_IGNORE, 2803,
               FT_DEFECT_RED) == 0);
  CHECK(becomes("# ignored 2803 r\n"));
  CHECK(change("# ignored 2803 rg\n", "", FT_FAULTY_LIST_ADD, 2803,
               FT_DEFECT_RED) == 0);
  CHECK(becomes("# ignored 2803 g\n2803 r\n"));
}

static void test_a_list_of_another_scanner_can_only_be_emptied(void) {
  static const char text[] =
    "2709 g\n4630 g\n# ignored 2803 r\n# scanner ZZ00000001\n";
  ft_faulty_list list = parse(text);
  CHECK(ft_is_faulty_list_of_another_scanner(&list, THIS_SCANNER));
  CHECK(ft_is_faulty_list_of_another_scanner(&list, ANOTHER_SCANNER) == false);
  CHECK(ft_is_faulty_list_of_another_scanner(&list, "") == false);
  CHECK(change(text, THIS_SCANNER, FT_FAULTY_LIST_ADD, 1000, 1) == -1);
  CHECK(strstr(g_error.message, ANOTHER_SCANNER) != NULL);
  CHECK(change(text, THIS_SCANNER, FT_FAULTY_LIST_IGNORE, 1000, 1) == -1);
  CHECK(change(text, THIS_SCANNER, FT_FAULTY_LIST_REMOVE, 4630, 7) == 0);
  CHECK(becomes("2709 g\n# ignored 2803 r\n# scanner ZZ00000001\n"));
}

static void test_pixels_another_scanner_ignored_are_not_ignored_here(void) {
  static const char text[] = "# ignored 2803 r\n# scanner ZZ00000001\n";
  ft_faulty_list list = parse(text);
  CHECK(ft_is_faulty_list_of_another_scanner(&list, THIS_SCANNER) == false);
  CHECK(change(text, THIS_SCANNER, FT_FAULTY_LIST_ADD, 2709, 2) == 0);
  CHECK(becomes("2709 g\n# scanner AB12345678\n"));
}

static void test_a_list_from_before_is_named_after_the_scanner(void) {
  static const char text[] = "# mine\n2709 g";
  ft_faulty_list list = parse(text);
  CHECK(ft_is_faulty_list_without_its_scanner(&list));
  memcpy(g_changed.text, text, strlen(text));
  g_changed.length =
    ft_replace_scanner_mark(g_changed.text, strlen(text), THIS_SCANNER);
  CHECK(g_changed.length == strlen(g_changed.text));
  CHECK(becomes("# mine\n2709 g\n# scanner AB12345678\n"));
  list = parse(g_changed.text);
  CHECK(ft_is_faulty_list_without_its_scanner(&list) == false);
  list = parse("# mine\n");
  CHECK(ft_is_faulty_list_without_its_scanner(&list) == false);
}

static void test_a_mark_is_replaced_never_doubled(void) {
  static const char text[] =
    "film = 1\n# scanner ZZ00000001\n# scanner ZZ000\nw = 2\n";
  memcpy(g_changed.text, text, strlen(text));
  g_changed.length =
    ft_replace_scanner_mark(g_changed.text, strlen(text), THIS_SCANNER);
  CHECK(becomes("film = 1\n# scanner ZZ000\nw = 2\n# scanner AB12345678\n"));
  char owner[FT_SCANNER_ID_BYTES + 1];
  CHECK(ft_find_scanner_mark(g_changed.text, g_changed.length, owner));
  CHECK(strcmp(owner, THIS_SCANNER) == 0);
  CHECK(ft_find_scanner_mark(NULL, 0, owner) == false && owner[0] == '\0');
}

static void test_a_pixel_outside_the_ccd_or_without_a_channel_is_refused(void) {
  CHECK(change("", "", FT_FAULTY_LIST_ADD, 142, 1) == -1);
  CHECK(change("", "", FT_FAULTY_LIST_ADD, 143, 1) == 0);
  CHECK(change("", "", FT_FAULTY_LIST_ADD, 8134, 1) == 0);
  CHECK(change("", "", FT_FAULTY_LIST_ADD, 8135, 1) == -1);
  CHECK(change("", "", FT_FAULTY_LIST_ADD, 2709, 0) == -1);
}

static void test_a_full_list_takes_no_more(void) {
  char text[1024] = "";
  size_t length = 0;
  for(int pixel = 0; pixel < FT_DEFECT_MAP_ENTRIES_MAX; pixel++) {
    length += (size_t)snprintf(text + length, sizeof text - length, "%d g\n",
                               2000 + pixel);
  }
  CHECK(change(text, "", FT_FAULTY_LIST_ADD, 1000, 1) == -1);
  CHECK(strstr(g_error.message, "64") != NULL);
}

static void test_a_list_too_long_to_store_is_refused(void) {
  static char text[FT_FAULTY_LIST_BYTES_MAX + 1];
  memset(text, '#', FT_FAULTY_LIST_BYTES_MAX - 1);
  text[FT_FAULTY_LIST_BYTES_MAX - 1] = '\n';
  CHECK(change(text, "", FT_FAULTY_LIST_ADD, 2709, 2) == -1);
}

int main(void) {
  test_the_marks_are_comments_to_the_older_parser();
  test_a_comment_that_only_looks_like_a_mark_is_a_comment();
  test_a_pixel_is_added_and_the_list_named_after_the_scanner();
  test_adding_what_is_there_adds_only_the_missing_channels();
  test_removing_keeps_the_other_pixels_channels_and_comments();
  test_the_last_pixel_removed_leaves_no_scanner();
  test_an_ignored_pixel_is_kept_until_it_is_added();
  test_a_list_of_another_scanner_can_only_be_emptied();
  test_pixels_another_scanner_ignored_are_not_ignored_here();
  test_a_list_from_before_is_named_after_the_scanner();
  test_a_mark_is_replaced_never_doubled();
  test_a_pixel_outside_the_ccd_or_without_a_channel_is_refused();
  test_a_full_list_takes_no_more();
  test_a_list_too_long_to_store_is_refused();
  return TEST_DONE();
}
