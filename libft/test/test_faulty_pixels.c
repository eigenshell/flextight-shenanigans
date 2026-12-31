/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_faulty_pixels.h"
#include "test/ftest.h"

#define GREEN 1

static const char RECORDED_TABLE[] =
  "Faul Pixs\0  7\n  6\n 14\n"
  "100\t  0\n 125\t+999\n1884\t+999\n5679\t+999\n 122\t+999\n1178\t+999\n"
  "1905\t+999\n3135\t+999\n"
  "100\t  0\n1885\t+999\n5679\t+999\n 123\t+999\n3977\t-105\n4694\t+999\n"
  "5676\t+999\n"
  "100\t  0\n  98\t-48\n\0 127\t+999\n 741\t+999\n1885\t+999\n1913\t+999\n"
  "3661\t-55\n\0004916\t-77\n\0005679\t+999\n6786\t+999\n3541\t-106\n"
  "3867\t+999\n4694\t+999\n5676\t+999\n6973\t-80\n\0001\n";
#define RECORDED_TABLE_BYTES (sizeof RECORDED_TABLE - 1)

static char
  g_merged[RECORDED_TABLE_BYTES + FT_FAULTY_TABLE_GROWS_AT_MOST_BYTES];
static size_t g_merged_bytes;

static uint32_t merge(const char* table, size_t table_bytes, const char* list) {
  ft_defects stored;
  ft_err error;
  CHECK(ft_parse_defects(list, strlen(list), &stored, &error) == 0);
  return ft_add_defects_to_faulty_table(table, table_bytes, &stored, g_merged,
                                        &g_merged_bytes);
}

static ft_faulty_pixels parse(const char* table, size_t table_bytes) {
  ft_faulty_pixels faulty;
  ft_parse_faulty_pixels(table, table_bytes, &faulty);
  return faulty;
}

static void test_a_stored_pixel_joins_its_channel_of_the_recorded_table(void) {
  CHECK(merge(RECORDED_TABLE, RECORDED_TABLE_BYTES, "2710 g\n") == 0);
  ft_faulty_pixels before = parse(RECORDED_TABLE, RECORDED_TABLE_BYTES);
  ft_faulty_pixels after = parse(g_merged, g_merged_bytes);
  CHECK(before.count_per_channel[0] == 7 && after.count_per_channel[0] == 7);
  CHECK(before.count_per_channel[1] == 5 && after.count_per_channel[1] == 6);
  CHECK(before.count_per_channel[2] == 9 && after.count_per_channel[2] == 9);
  static const char added[] = "2710\t+999\tadded\n";
  const char* at = strstr(g_merged + sizeof "Faul Pixs", added);
  CHECK(at != NULL);
  if(at == NULL) return;
  size_t before_it = (size_t)(at - g_merged);
  size_t added_bytes = sizeof added - 1;
  CHECK(g_merged_bytes == RECORDED_TABLE_BYTES + added_bytes);
  CHECK(memcmp(g_merged, RECORDED_TABLE, before_it) == 0);
  CHECK(memcmp(at + added_bytes, RECORDED_TABLE + before_it,
               RECORDED_TABLE_BYTES - before_it) == 0);
}

static void test_an_added_pixel_is_told_from_the_scanners_own(void) {
  merge(RECORDED_TABLE, RECORDED_TABLE_BYTES, "2710 g\n1885 g\n");
  ft_faulty_pixels own;
  CHECK(ft_parse_scanners_own_faulty_pixels(g_merged, g_merged_bytes, &own) ==
        21);
  ft_faulty_pixels recorded = parse(RECORDED_TABLE, RECORDED_TABLE_BYTES);
  for(int channel = 0; channel < 3; channel++) {
    uint32_t count = recorded.count_per_channel[channel];
    CHECK(own.count_per_channel[channel] == count);
    CHECK(memcmp(own.ccd_pixels[channel], recorded.ccd_pixels[channel],
                 count * sizeof(int32_t)) == 0);
  }
}

static void test_no_stored_pixel_leaves_the_table_as_it_is(void) {
  CHECK(merge(RECORDED_TABLE, RECORDED_TABLE_BYTES, "# none\n") == 0);
  CHECK(g_merged_bytes == RECORDED_TABLE_BYTES);
  CHECK(memcmp(g_merged, RECORDED_TABLE, RECORDED_TABLE_BYTES) == 0);
  CHECK(merge(NULL, 0, "") == 0);
  CHECK(g_merged_bytes == 0);
}

static void test_a_missing_table_is_made_of_the_stored_pixels(void) {
  CHECK(merge(NULL, 0, "2710 g\n40 rb\n") == 0);
  ft_faulty_pixels faulty = parse(g_merged, g_merged_bytes);
  CHECK(faulty.count_per_channel[0] == 1 && faulty.ccd_pixels[0][0] == 40);
  CHECK(faulty.count_per_channel[1] == 1 && faulty.ccd_pixels[1][0] == 2710);
  CHECK(faulty.count_per_channel[2] == 1 && faulty.ccd_pixels[2][0] == 40);
}

static void test_a_table_cut_short_gets_the_channels_it_lacks(void) {
  static const char only_red[] = "Faul Pixs\n100\t0\n125\t+999";
  CHECK(merge(only_red, sizeof only_red - 1, "9 r\n2710 b\n") == 0);
  ft_faulty_pixels faulty = parse(g_merged, g_merged_bytes);
  CHECK(faulty.count_per_channel[0] == 2);
  CHECK(faulty.count_per_channel[1] == 0);
  CHECK(faulty.count_per_channel[2] == 1 && faulty.ccd_pixels[2][0] == 2710);
}

static void test_a_table_cut_short_after_a_channel_starts_keeps_its_lines_apart(
  void) {
  static const char no_newline[] = "Faul Pixs\n100\t0\n125\t+999\n100\t0";
  CHECK(merge(no_newline, sizeof no_newline - 1, "2710 g\n") == 0);
  ft_faulty_pixels faulty = parse(g_merged, g_merged_bytes);
  CHECK(faulty.count_per_channel[0] == 1);
  CHECK(faulty.count_per_channel[GREEN] == 1);
  CHECK(faulty.ccd_pixels[GREEN][0] == 2710);
}

static void test_a_pixel_listed_already_is_not_added_twice(void) {
  CHECK(merge(RECORDED_TABLE, RECORDED_TABLE_BYTES, "1885 g\n") == 0);
  CHECK(g_merged_bytes == RECORDED_TABLE_BYTES);
  CHECK(merge(RECORDED_TABLE, RECORDED_TABLE_BYTES, "2710 g\n2710\n") == 0);
  ft_faulty_pixels faulty = parse(g_merged, g_merged_bytes);
  CHECK(faulty.count_per_channel[0] == 8);
  CHECK(faulty.count_per_channel[GREEN] == 6);
  CHECK(faulty.count_per_channel[2] == 10);
}

static void test_a_pixel_listed_as_merely_dim_is_added(void) {
  CHECK(merge(RECORDED_TABLE, RECORDED_TABLE_BYTES, "3977 g\n") == 0);
  CHECK(parse(g_merged, g_merged_bytes).count_per_channel[GREEN] == 6);
}

static void test_pixels_a_full_channel_has_no_room_for_are_counted(void) {
  char list[FT_DEFECT_MAP_ENTRIES_MAX * sizeof "3000 g\n"];
  size_t used = 0;
  for(int pixel = 0; pixel < FT_DEFECT_MAP_ENTRIES_MAX; pixel++) {
    used +=
      (size_t)snprintf(list + used, sizeof list - used, "%d g\n", 3000 + pixel);
  }
  CHECK(merge(RECORDED_TABLE, RECORDED_TABLE_BYTES, list) == 5);
  ft_faulty_pixels faulty = parse(g_merged, g_merged_bytes);
  CHECK(faulty.count_per_channel[GREEN] == FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
  CHECK(faulty.count_per_channel[0] == 7 && faulty.count_per_channel[2] == 9);
}

static void test_the_longest_list_grows_a_table_no_more_than_promised(void) {
  char list[FT_DEFECT_MAP_ENTRIES_MAX * sizeof "65535\n"];
  size_t used = 0;
  for(int pixel = 0; pixel < FT_DEFECT_MAP_ENTRIES_MAX; pixel++) {
    used +=
      (size_t)snprintf(list + used, sizeof list - used, "%d\n", 65535 - pixel);
  }
  CHECK(merge(NULL, 0, list) == 0);
  CHECK(g_merged_bytes <= FT_FAULTY_TABLE_GROWS_AT_MOST_BYTES);
  ft_faulty_pixels faulty = parse(g_merged, g_merged_bytes);
  for(int channel = 0; channel < 3; channel++) {
    CHECK(faulty.count_per_channel[channel] ==
          FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
  }
}

static uint32_t count_without_room_in_a_table_of(uint32_t red, uint32_t green) {
  static char table[8192];
  const uint32_t entries[2] = {red, green};
  size_t used = (size_t)snprintf(table, sizeof table, "Faul Pixs\n");
  for(int channel = 0; channel < 2; channel++) {
    used += (size_t)snprintf(table + used, sizeof table - used, "100\t  0\n");
    for(uint32_t entry = 0; entry < entries[channel]; entry++) {
      used +=
        (size_t)snprintf(table + used, sizeof table - used,
                         "%4u\t+999\n1500\t-105\n", (unsigned)(200 + entry));
    }
  }
  ft_faulty_pixels faulty = parse(table, used);
  uint32_t without_room = ft_count_faulty_pixels_without_room(table, used);
  CHECK(faulty.count_per_channel[0] +
          faulty.count_per_channel[GREEN] +
          without_room ==
        red + green);
  return without_room;
}

static void test_the_tables_entries_past_a_full_channel_are_counted(void) {
  CHECK(count_without_room_in_a_table_of(0, 0) == 0);
  CHECK(count_without_room_in_a_table_of(64, 64) == 0);
  CHECK(count_without_room_in_a_table_of(3, 70) == 6);
  CHECK(count_without_room_in_a_table_of(65, 66) == 3);
  CHECK(ft_count_faulty_pixels_without_room(RECORDED_TABLE,
                                            RECORDED_TABLE_BYTES) == 0);
  CHECK(ft_count_faulty_pixels_without_room(NULL, 0) == 0);
}

static void test_a_bad_list_names_its_line(void) {
  ft_defects stored;
  ft_err error;
  static const char bad[] = "2710 g\n# stuck\n12 x\n";
  CHECK(ft_parse_defects(bad, sizeof bad - 1, &stored, &error) == -1);
  CHECK(strcmp(error.message,
               "faulty file line 3: channel 'x' is not r, g or b") == 0);
}

static const char FLEXCOLOR_TABLE[] =
  "Faul Pixs\0  2\n  0\n  4\n"
  "100\t  0\n 100\t+999\n1000\t+999\n"
  "100\t  0\n"
  "100\t  0\n1000\t+999\n  98\t-48\n\0 100\t+999\n2000\t+999\n1\n";
static const char FACTORY_TABLE[] =
  "Faul Pixs\0  2\r  0\r  4\r"
  "1000\t  0 100\t+999\r1000\t+999\r"
  "1000\t  0"
  "1000\t  01000\t+999\r  98\t-48\r\0 100\t+999\r2000\t+999\r1\r";
#define FACTORY_TABLE_BYTES (sizeof FACTORY_TABLE - 1)
typedef char
  both_forms_are_as_long[sizeof FACTORY_TABLE == sizeof FLEXCOLOR_TABLE ? 1
                                                                        : -1];

static void check_same_pixels(const ft_faulty_pixels* got,
                              const ft_faulty_pixels* want) {
  for(int channel = 0; channel < 3; channel++) {
    uint32_t count = want->count_per_channel[channel];
    CHECK(got->count_per_channel[channel] == count);
    CHECK(memcmp(got->ccd_pixels[channel], want->ccd_pixels[channel],
                 count * sizeof(int32_t)) == 0);
  }
}

static void test_the_factory_form_lists_the_same_pixels(void) {
  ft_faulty_pixels flexcolor =
    parse(FLEXCOLOR_TABLE, sizeof FLEXCOLOR_TABLE - 1);
  ft_faulty_pixels factory = parse(FACTORY_TABLE, FACTORY_TABLE_BYTES);
  CHECK(factory.count_per_channel[0] == 2);
  CHECK(factory.ccd_pixels[0][0] == 100 && factory.ccd_pixels[0][1] == 1000);
  CHECK(factory.count_per_channel[GREEN] == 0);
  CHECK(factory.count_per_channel[2] == 3);
  CHECK(factory.ccd_pixels[2][0] == 1000);
  check_same_pixels(&factory, &flexcolor);
}

static void test_stored_pixels_join_the_factory_form(void) {
  static const char list[] = "1000 rg\n2710\n";
  CHECK(merge(FLEXCOLOR_TABLE, sizeof FLEXCOLOR_TABLE - 1, list) == 0);
  ft_faulty_pixels flexcolor = parse(g_merged, g_merged_bytes);
  CHECK(flexcolor.count_per_channel[GREEN] == 2);
  CHECK(merge(FACTORY_TABLE, FACTORY_TABLE_BYTES, list) == 0);
  ft_faulty_pixels factory = parse(g_merged, g_merged_bytes);
  check_same_pixels(&factory, &flexcolor);
  ft_faulty_pixels own;
  ft_parse_scanners_own_faulty_pixels(g_merged, g_merged_bytes, &own);
  ft_faulty_pixels before = parse(FACTORY_TABLE, FACTORY_TABLE_BYTES);
  check_same_pixels(&own, &before);
}

static void test_no_stored_pixel_leaves_the_factory_form_as_it_is(void) {
  CHECK(merge(FACTORY_TABLE, FACTORY_TABLE_BYTES, "") == 0);
  CHECK(g_merged_bytes == FACTORY_TABLE_BYTES);
  CHECK(memcmp(g_merged, FACTORY_TABLE, FACTORY_TABLE_BYTES) == 0);
}

static void test_any_unsigned_second_number_starts_a_channel(void) {
  static const char table[] =
    "Faul Pixs\0  1\r  1\r  1\r"
    "1000\t  0 125\t+999\r1200\t 251885\t+999\r 900\t100 741\t+999\r1\r";
  ft_faulty_pixels faulty = parse(table, sizeof table - 1);
  CHECK(faulty.count_per_channel[0] == 1);
  CHECK(faulty.ccd_pixels[0][0] == 125);
  CHECK(faulty.count_per_channel[GREEN] == 1);
  CHECK(faulty.ccd_pixels[GREEN][0] == 1885);
  CHECK(faulty.count_per_channel[2] == 1);
  CHECK(faulty.ccd_pixels[2][0] == 741);
}

static void test_a_fourth_channel_is_not_read(void) {
  static const char table[] =
    "Faul Pixs\n100\t0\n1\t+999\n100\t0\n2\t+999\n100\t0\n3\t+999\n"
    "100\t0\n4\t+999\n";
  ft_faulty_pixels faulty = parse(table, sizeof table - 1);
  for(int channel = 0; channel < 3; channel++) {
    CHECK(faulty.count_per_channel[channel] == 1);
    CHECK(faulty.ccd_pixels[channel][0] == channel + 1);
  }
}

int main(void) {
  test_the_factory_form_lists_the_same_pixels();
  test_stored_pixels_join_the_factory_form();
  test_no_stored_pixel_leaves_the_factory_form_as_it_is();
  test_any_unsigned_second_number_starts_a_channel();
  test_a_fourth_channel_is_not_read();
  test_a_stored_pixel_joins_its_channel_of_the_recorded_table();
  test_an_added_pixel_is_told_from_the_scanners_own();
  test_no_stored_pixel_leaves_the_table_as_it_is();
  test_a_missing_table_is_made_of_the_stored_pixels();
  test_a_table_cut_short_gets_the_channels_it_lacks();
  test_a_table_cut_short_after_a_channel_starts_keeps_its_lines_apart();
  test_a_pixel_listed_already_is_not_added_twice();
  test_a_pixel_listed_as_merely_dim_is_added();
  test_pixels_a_full_channel_has_no_room_for_are_counted();
  test_the_longest_list_grows_a_table_no_more_than_promised();
  test_the_tables_entries_past_a_full_channel_are_counted();
  test_a_bad_list_names_its_line();
  return TEST_DONE();
}
