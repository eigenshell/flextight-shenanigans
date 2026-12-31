/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_text.h"
#include "ft_motor_positions.h"
#include "test/ftest.h"

typedef struct flexcolor_position {
  double scale_ppi;
  int64_t ccd_steps;
  int64_t lens_steps;
} flexcolor_position;

static const flexcolor_position FLEXCOLOR_P4_ON_THE_REFERENCE_SCANNER[] = {
  {1800, 402672, 657161}, {2400, 458292, 778812}, {3200, 461553, 870051},
  {4000, 428352, 924794}, {5760, 301831, 991703}, {6300, 255524, 1004737},
};
#define FLEXCOLOR_POSITION_COUNT                  \
  (sizeof FLEXCOLOR_P4_ON_THE_REFERENCE_SCANNER / \
   sizeof FLEXCOLOR_P4_ON_THE_REFERENCE_SCANNER[0])

typedef struct page_text {
  char bytes[1024];
} page_text;

static void put_slot(page_text* page, uint32_t slot, const char* text) {
  memcpy(page->bytes + 0x42 + 24 * slot, text, 24);
}

static page_text make_reference_page(void) {
  page_text page;
  memset(page.bytes, 0, sizeof page.bytes);
  memcpy(page.bytes + 0x2c, "IMACON    ", 11);
  memcpy(page.bytes + 0x37, "FP00804010", 11);
  for(uint32_t slot = 0; slot < FT_MOTOR_POSITIONS_SLOT_COUNT; slot++) {
    put_slot(&page, slot, "      0,      0,      0,");
  }
  put_slot(&page, 3, " 273600,1000000, 592328,");
  put_slot(&page, 7, "0316600,0530000,0143510,");
  put_slot(&page, 10, "199940136,199937144,1\0\0\0");
  put_slot(&page, 16, " 466453, 833910, 281940,");
  put_slot(&page, 18, "  57377, 217608,  95504,");
  return page;
}

static ft_lens lens_of_page_or_fail(const page_text* page) {
  ft_motor_positions_page read;
  char focus_txt[2048];
  size_t length = 0;
  ft_err e = {""};
  ft_lens lens;
  memset(&lens, 0, sizeof lens);
  CHECK(
    ft_read_motor_positions_page((const uint8_t*)page->bytes, 0x222, &read));
  CHECK(ft_make_focus_txt_of_motor_positions_page(
          &read, focus_txt, sizeof focus_txt, &length, &e) == 0);
  CHECK(length == strlen(focus_txt));
  CHECK(strncmp(focus_txt,
                "# motor positions in scanner FP00804010\nfilm = ", 47) == 0);
  CHECK(ft_parse_lens(&lens, focus_txt, length, &e) == 0);
  return lens;
}

static void test_page_in_the_scanner_gives_flexcolors_curve_within_one_step(
  void) {
  page_text page = make_reference_page();
  ft_lens lens = lens_of_page_or_fail(&page);
  CHECK(lens.correction_count == 0);
  for(size_t i = 0; i < FLEXCOLOR_POSITION_COUNT; i++) {
    const flexcolor_position* want = &FLEXCOLOR_P4_ON_THE_REFERENCE_SCANNER[i];
    int64_t ccd, lens_steps;
    CHECK(ft_find_optics_positions(&lens, want->scale_ppi, &ccd, &lens_steps) ==
          0);
    CHECK(llabs(ccd - want->ccd_steps) <= 1);
    CHECK(llabs(lens_steps - want->lens_steps) <= 1);
  }
}

static void test_page_gives_the_ccd_centre_stored_in_slot_15(void) {
  page_text page = make_reference_page();
  CHECK(lens_of_page_or_fail(&page).ccd_centre_pixel == 4000);
  put_slot(&page, 15, "      0,      0,   3951,");
  CHECK(lens_of_page_or_fail(&page).ccd_centre_pixel == 3951);
  put_slot(&page, 15, "      0,      0,  25800,");
  CHECK(lens_of_page_or_fail(&page).ccd_centre_pixel == 4000);
}

static void test_page_flexcolor_did_not_write_is_refused(void) {
  page_text page = make_reference_page();
  ft_motor_positions_page read;
  const uint8_t* bytes = (const uint8_t*)page.bytes;
  CHECK(ft_read_motor_positions_page(bytes, 0x221, &read) == false);
  page.bytes[0x2c] = '\xff';
  CHECK(ft_read_motor_positions_page(bytes, 0x222, &read) == false);
}

static void check_page_with_slot_refused(uint32_t slot, const char* text,
                                         const char* reason) {
  page_text page = make_reference_page();
  put_slot(&page, slot, text);
  ft_motor_positions_page read;
  CHECK(ft_read_motor_positions_page((const uint8_t*)page.bytes, 0x222, &read));
  char focus_txt[2048];
  size_t length = 0;
  ft_err e = {""};
  CHECK(ft_make_focus_txt_of_motor_positions_page(
          &read, focus_txt, sizeof focus_txt, &length, &e) == -1);
  if(strcmp(e.message, reason) != 0) fprintf(stderr, "got: %s\n", e.message);
  CHECK(strcmp(e.message, reason) == 0);
}

static void test_page_without_a_usable_focus_point_is_refused(void) {
  check_page_with_slot_refused(
    7, "      0,      0,      0,",
    "motor positions: focus point 7 (CCD 0, OPTIC 0) is outside the "
    "safe motor range");
  check_page_with_slot_refused(7, " 3166x0, 530000, 143510,",
                               "motor positions: no focus point 7");
}

#define DOES_NOT_FIT(slot, ppi)                              \
  "motor positions: focus point " slot " is stored for " ppi \
  " ppi "                                                    \
  "and does not fit the others there"

static void test_page_with_a_wrong_digit_in_a_focus_point_is_refused(void) {
  check_page_with_slot_refused(7, " 316600, 930000, 143510,",
                               DOES_NOT_FIT("3", "5923"));
  check_page_with_slot_refused(7, " 316600, 590000, 143510,",
                               DOES_NOT_FIT("3", "5923"));
  check_page_with_slot_refused(16, " 416453, 833910, 281940,",
                               DOES_NOT_FIT("3", "5923"));
  check_page_with_slot_refused(3, " 373600,1000000, 592328,",
                               DOES_NOT_FIT("3", "5923"));
  check_page_with_slot_refused(18, "  57377, 297608,  95504,",
                               DOES_NOT_FIT("3", "5923"));
}

static void test_page_with_flexcolors_defaults_is_accepted(void) {
  page_text page = make_reference_page();
  put_slot(&page, 3, " 299500,1000000, 576000,");
  put_slot(&page, 7, " 316000, 530000, 144000,");
  put_slot(&page, 16, " 466000, 834000, 280000,");
  put_slot(&page, 18, "  60000, 218000,  96000,");
  ft_lens lens = lens_of_page_or_fail(&page);
  int64_t ccd = 0, lens_steps = 0;
  CHECK(ft_find_optics_positions(&lens, 6300, &ccd, &lens_steps) == 0);
  CHECK(ccd == 251069 && lens_steps == 1013777);
}

static void test_focus_txt_with_slots_of_an_earlier_import_still_reads(void) {
  static const char IMPORTED[] =
    "# motor positions file FP00804010\nfilm = 1475000\nw = 255000\n"
    "fl = 318000\nflc = 316000\np = 0.000354\n"
    "slot = 3 273600 1000000 592328\ninfo = 0 Flextight\n";
  ft_lens lens;
  ft_err e = {""};
  CHECK(ft_parse_lens(&lens, IMPORTED, strlen(IMPORTED), &e) == 0);
  CHECK(lens.focal_length_steps == 318000);
}

int main(void) {
  test_page_in_the_scanner_gives_flexcolors_curve_within_one_step();
  test_page_gives_the_ccd_centre_stored_in_slot_15();
  test_page_flexcolor_did_not_write_is_refused();
  test_page_without_a_usable_focus_point_is_refused();
  test_page_with_a_wrong_digit_in_a_focus_point_is_refused();
  test_page_with_flexcolors_defaults_is_accepted();
  test_focus_txt_with_slots_of_an_earlier_import_still_reads();
  return TEST_DONE();
}
