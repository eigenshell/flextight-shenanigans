/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "qx_dark.h"
#include "test/ftest.h"

#define PIXELS 400
#define LINES 120
#define SICK 200
#define SICK_CCD_PIXEL "343"
#define SCANNER "AB12345678"
#define HEADER(crop, bin, line_period) \
  "crop=" crop "\npx=400\nx=0\nbin=" bin "\nline_period=" line_period "\n"
#define USUAL_HEADER HEADER("0", "1", "2")

static const char FAUL[] =
  "Faul Pixs\n100\t0\n1884\t+999\n100\t0\n1884\t+999\n2709\t+999\tadded\n"
  "100\t0\n";

static uint16_t g_samples[LINES * PIXELS * 3];
static qx_dark_collector g_collector;
static qx_out g_history;
static qx_out g_out;
static uint32_t g_task;

static void make_calibration(uint32_t sick_above) {
  for(uint32_t i = 0; i < LINES * PIXELS * 3; i++) {
    g_samples[i] = (uint16_t)(270 + i % 5);
  }
  for(uint32_t line = 0; line < LINES; line++) {
    g_samples[(line * PIXELS + SICK) * 3 + 1] = (uint16_t)(272 + sick_above);
  }
}

static int32_t collect(const char* header) {
  g_task++;
  qx_dark_calibration calibration = {
    g_samples, sizeof g_samples, header, strlen(header), FAUL, sizeof FAUL - 1,
    3,         g_task,           20812};
  ft_err error = {""};
  return qx_dark_collect(&g_collector, &calibration, &error);
}

static qx_dark_stored get_stored(const char* list, const char* scanner_id) {
  qx_dark_stored stored = {g_history.bytes, g_history.length, list,
                           strlen(list), scanner_id};
  return stored;
}

static size_t fold(const char* list, const char* scanner_id) {
  qx_dark_stored stored = get_stored(list, scanner_id);
  ft_err error = {""};
  CHECK(qx_dark_fold_into_history(&g_collector, &stored, &g_out, &error) == 0);
  qx_dark_forget_oldest(&g_collector, g_collector.count);
  CHECK(g_collector.oldest_or_null == NULL);
  if(g_out.length > 0) {
    qx_out_clear(&g_history);
    CHECK(qx_out_append_bytes(&g_history, g_out.bytes, g_out.length, NULL) ==
          0);
  }
  return g_out.length;
}

static bool state_is(const char* list, const char* scanner_id,
                     const char* expected) {
  qx_dark_stored stored = get_stored(list, scanner_id);
  ft_err error = {""};
  CHECK(qx_dark_write_setup_state(&stored, &g_out, &error) == 0);
  bool is_same = g_out.length == strlen(expected) &&
                 memcmp(g_out.bytes, expected, g_out.length) == 0;
  if(is_same == false) {
    fprintf(stderr, "state: %.*s\n", (int)g_out.length, (char*)g_out.bytes);
  }
  return is_same;
}

static void start(void) {
  qx_out_clear(&g_history);
  qx_dark_forget_oldest(&g_collector, UINT32_MAX);
  g_task = 0;
}

static void see_the_sick_pixel_jump_twice(void) {
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  make_calibration(30);
  CHECK(collect(USUAL_HEADER) == 0);
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  CHECK(g_collector.count == 3);
  CHECK(fold("", SCANNER) > 0);
}

#define HOW_IT_JUMPED ",\"jumps\":2,\"largest\":30,\"day\":20812"
#define OWN "\"own\":[{\"pixel\":1884,\"channels\":\"rg\"}]"
#define NOTHING_ELSEWHERE \
  "{\"scanner\":\"AB12345678\",\"list_of_another\":null,"
#define HISTORY_IS_HERE "\"history_of_another\":null,"

static void test_a_pixel_that_jumped_twice_is_suggested_until_listed(void) {
  start();
  CHECK(state_is("", SCANNER,
                 NOTHING_ELSEWHERE HISTORY_IS_HERE
                 "\"added\":[],\"own\":[],\"suggested\":[]}"));
  see_the_sick_pixel_jump_twice();
  CHECK(state_is("", SCANNER,
                 NOTHING_ELSEWHERE HISTORY_IS_HERE
                 "\"added\":[]," OWN
                 ",\"suggested\":[{\"pixel\":" SICK_CCD_PIXEL
                 ",\"channels\":\"g\"" HOW_IT_JUMPED "}]}"));
  CHECK(state_is("343 g\n343 b\n", SCANNER,
                 NOTHING_ELSEWHERE HISTORY_IS_HERE
                 "\"added\":[{\"pixel\":343,\"channels\":\"gb\"}]," OWN
                 ",\"suggested\":[]}"));
  CHECK(state_is("# ignored 343 g\n", SCANNER,
                 NOTHING_ELSEWHERE HISTORY_IS_HERE "\"added\":[]," OWN
                                                   ",\"suggested\":[]}"));
}

static void test_nothing_new_leaves_the_history_unwritten(void) {
  start();
  see_the_sick_pixel_jump_twice();
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  CHECK(fold("", SCANNER) == 0);
  CHECK(fold("", SCANNER) == 0);
}

static void test_a_binned_scan_is_skipped(void) {
  start();
  make_calibration(0);
  CHECK(collect(HEADER("0", "2", "2")) == 0);
  CHECK(g_collector.count == 0);
}

static void test_levels_of_another_line_time_are_not_compared(void) {
  start();
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  make_calibration(30);
  CHECK(collect(HEADER("0", "1", "5")) == 0);
  CHECK(collect(HEADER("0", "1", "5")) == 0);
  CHECK(collect("crop=0\npx=400\nx=0\nbin=1\n") == 0);
  CHECK(collect("crop=0\npx=400\nx=0\nbin=1\n") == 0);
  fold("", SCANNER);
  CHECK(state_is("", SCANNER,
                 NOTHING_ELSEWHERE HISTORY_IS_HERE "\"added\":[]," OWN
                                                   ",\"suggested\":[]}"));
}

static void test_another_scanner_uses_neither_the_list_nor_the_history(void) {
  start();
  see_the_sick_pixel_jump_twice();
  CHECK(state_is("2709 g\n# scanner AB12345678\n", "ZZ00000001",
                 "{\"scanner\":\"ZZ00000001\","
                 "\"list_of_another\":\"AB12345678\","
                 "\"history_of_another\":\"AB12345678\","
                 "\"added\":[{\"pixel\":2709,\"channels\":\"g\"}],"
                 "\"own\":[],\"suggested\":[]}"));
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  CHECK(fold("2709 g\n# scanner AB12345678\n", "ZZ00000001") == 0);
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  CHECK(fold("", "ZZ00000001") > 0);
  CHECK(state_is("", "ZZ00000001",
                 "{\"scanner\":\"ZZ00000001\",\"list_of_another\":null,"
                 "\"history_of_another\":null,\"added\":[]," OWN
                 ",\"suggested\":[]}"));
}

static void test_a_scanner_without_an_id_leaves_no_history(void) {
  start();
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  CHECK(fold("", "") == 0);
}

static void test_with_the_scanner_off_the_last_state_still_shows(void) {
  start();
  see_the_sick_pixel_jump_twice();
  CHECK(state_is("2709 g\n", "",
                 "{\"scanner\":null,\"list_of_another\":null,"
                 "\"history_of_another\":null,"
                 "\"added\":[{\"pixel\":2709,\"channels\":\"g\"}]," OWN
                 ",\"suggested\":[{\"pixel\":" SICK_CCD_PIXEL
                 ",\"channels\":\"g\"" HOW_IT_JUMPED "}]}"));
}

static void test_a_calibration_that_does_not_fit_its_header_is_refused(void) {
  start();
  make_calibration(0);
  CHECK(collect("crop=0\npx=401\nx=0\nbin=1\n") == -1);
  CHECK(collect("crop=0\nbin=1\n") == -1);
  CHECK(g_collector.count == 0);
}

static void test_a_damaged_history_starts_afresh(void) {
  start();
  CHECK(qx_out_append_bytes(&g_history, "DKH1 not really", 15, NULL) == 0);
  make_calibration(0);
  CHECK(collect(USUAL_HEADER) == 0);
  CHECK(fold("", SCANNER) > 0);
}

static void test_the_list_is_changed_as_text(void) {
  start();
  qx_dark_stored stored = get_stored("", SCANNER);
  ft_faulty_list_change change = {FT_FAULTY_LIST_ADD, 2709, FT_DEFECT_GREEN};
  ft_err error = {""};
  CHECK(qx_dark_change_list(&stored, &change, &g_out, &error) == 0);
  static const char expected[] = "2709 g\n# scanner AB12345678\n";
  CHECK(g_out.length == sizeof expected - 1 &&
        memcmp(g_out.bytes, expected, g_out.length) == 0);
  change.ccd_pixel = 9;
  CHECK(qx_dark_change_list(&stored, &change, &g_out, &error) == -1);
}

int main(void) {
  test_a_pixel_that_jumped_twice_is_suggested_until_listed();
  test_nothing_new_leaves_the_history_unwritten();
  test_a_binned_scan_is_skipped();
  test_levels_of_another_line_time_are_not_compared();
  test_another_scanner_uses_neither_the_list_nor_the_history();
  test_a_scanner_without_an_id_leaves_no_history();
  test_with_the_scanner_off_the_last_state_still_shows();
  test_a_calibration_that_does_not_fit_its_header_is_refused();
  test_a_damaged_history_starts_afresh();
  test_the_list_is_changed_as_text();
  qx_dark_forget_oldest(&g_collector, UINT32_MAX);
  qx_out_free(&g_history);
  qx_out_free(&g_out);
  return TEST_DONE();
}
