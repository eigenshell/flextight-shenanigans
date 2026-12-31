/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_text.h"
#include "ft_motor_positions.h"
#include "test/ftest.h"

static const char REFERENCE_FILE[] =
  "CCD0=375666\nOPTIC0=961601\nDRUM0=43000\n"
  "CCD1=462608\nOPTIC1=871470\nDRUM1=25800\n"
  "CCD3=273600\nOPTIC3=1000000\nDRUM3=592328\n"
  "CCD4=56674\nOPTIC4=217000\nDRUM4=18000\n"
  "CCD7=316600\nOPTIC7=530000\nDRUM7=143510\n"
  "CCD10=1999401\nOPTIC10=1768843\nDRUM10=1027549\n"
  "CCD16=466453\nOPTIC16=833910\nDRUM16=281940\n"
  "CCD18=57377\nOPTIC18=217608\nDRUM18=95504\n"
  "INFO0=Flextight\nINFO1=Precision\nINFO2=II\nINFO3=4.8.13\nINFO4=Mac\n"
  "INFO5=FP00804010\n"
  "\n"
  "Factory registration number 0000-0000\n"
  "Registered with Imacon\n"
  "Last maintenance\t2005-03-14\n"
  "Scans in total\t5678\n";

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

static ft_motor_positions_import import_or_fail(const char* text) {
  ft_motor_positions_import import;
  static char carried_focusmap[1 << 16];
  ft_err e = {""};
  int32_t result = ft_import_motor_positions(
    text, strlen(text), &import, carried_focusmap, sizeof carried_focusmap, &e);
  if(result != 0) fprintf(stderr, "import refused: %s\n", e.message);
  CHECK(result == 0);
  return import;
}

static void test_reference_file_gives_flexcolors_curve_within_one_step(void) {
  ft_motor_positions_import import = import_or_fail(REFERENCE_FILE);
  ft_lens lens;
  ft_err e;
  CHECK(ft_parse_lens(&lens, import.focus_txt, strlen(import.focus_txt), &e) ==
        0);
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

static void test_scanner_id_is_info5(void) {
  ft_motor_positions_import import = import_or_fail(REFERENCE_FILE);
  CHECK(strcmp(import.scanner_id_or_empty, "FP00804010") == 0);
}

static void with_crlf(const char* text, char* crlf_text, size_t capacity) {
  size_t length = 0;
  for(; *text != '\0' && length + 2 < capacity; text++) {
    if(*text == '\n') crlf_text[length++] = '\r';
    crlf_text[length++] = *text;
  }
  crlf_text[length] = '\0';
}

static void test_crlf_file_imports_like_lf(void) {
  static char crlf_file[sizeof REFERENCE_FILE * 2];
  with_crlf(REFERENCE_FILE, crlf_file, sizeof crlf_file);
  ft_motor_positions_import lf = import_or_fail(REFERENCE_FILE);
  ft_motor_positions_import crlf = import_or_fail(crlf_file);
  CHECK(strcmp(lf.focus_txt, crlf.focus_txt) == 0);
  CHECK(strcmp(crlf.scanner_id_or_empty, "FP00804010") == 0);
}

static ft_lens parse_lens_or_fail(const char* focus_txt) {
  ft_lens lens;
  ft_err e = {""};
  int32_t result = ft_parse_lens(&lens, focus_txt, strlen(focus_txt), &e);
  if(result != 0) fprintf(stderr, "focus.txt refused: %s\n", e.message);
  CHECK(result == 0);
  return lens;
}

static bool lenses_are_equal(const char* focus_txt, const char* other) {
  ft_lens a = parse_lens_or_fail(focus_txt);
  ft_lens b = parse_lens_or_fail(other);
  return a.film_steps == b.film_steps &&
         a.image_distance_offset_steps == b.image_distance_offset_steps &&
         a.focal_length_steps == b.focal_length_steps &&
         a.pixel_pitch_inches == b.pixel_pitch_inches &&
         a.ccd_focal_length_steps_or_0_same_as_lens ==
           b.ccd_focal_length_steps_or_0_same_as_lens &&
         a.correction_count == b.correction_count;
}

static void test_line_order_info_and_trailing_text_do_not_matter(void) {
  static const char only_focus_points_shuffled[] =
    "OPTIC18=217608\nCCD7=316600\nOPTIC16=833910\nCCD3=273600\n"
    "CCD18=57377\nOPTIC7=530000\nCCD16=466453\nOPTIC3=1000000";
  ft_motor_positions_import full = import_or_fail(REFERENCE_FILE);
  ft_motor_positions_import bare = import_or_fail(only_focus_points_shuffled);
  CHECK(lenses_are_equal(full.focus_txt, bare.focus_txt));
  CHECK(strncmp(bare.focus_txt, "# motor positions file\nfilm = ", 30) == 0);
  CHECK(strcmp(bare.scanner_id_or_empty, "") == 0);
}

static void check_refused(const char* text, const char* reason) {
  ft_motor_positions_import import;
  strcpy(import.focus_txt, "untouched");
  ft_err e = {""};
  char carried_focusmap[64];
  CHECK(ft_import_motor_positions(text, strlen(text), &import, carried_focusmap,
                                  sizeof carried_focusmap, &e) == -1);
  if(strcmp(e.message, reason) != 0) fprintf(stderr, "got: %s\n", e.message);
  CHECK(strcmp(e.message, reason) == 0);
  CHECK(strcmp(import.focus_txt, "untouched") == 0);
}

static void test_missing_focus_point_is_refused(void) {
  check_refused(
    "CCD3=273600\nOPTIC3=1000000\nCCD16=466453\nOPTIC16=833910\n"
    "CCD7=316600\nOPTIC7=530000\nCCD18=57377\n",
    "motor positions file: focus point 18 has no OPTIC");
  check_refused("Not a motor positions file\n",
                "motor positions file: focus point 3 has no CCD");
}

static void test_repeated_key_is_refused(void) {
  check_refused("CCD3=273600\nOPTIC3=1000000\nCCD3=273600\n",
                "motor positions file line 3: CCD3 twice");
  check_refused("INFO5=FP00804010\r\nINFO5=FP00804011\r\n",
                "motor positions file line 2: INFO5 twice");
}

static void test_value_that_is_not_a_whole_number_is_refused(void) {
  check_refused("CCD3=273600.5\n",
                "motor positions file line 1: CCD3 is not a whole number");
  check_refused("DRUM12=\n",
                "motor positions file line 1: DRUM12 is not a whole number");
}

static const char* write_focus_points(const int32_t slot_16[2],
                                      const int32_t slot_18[2]) {
  static char file[256];
  snprintf(file, sizeof file,
           "CCD3=299500\nOPTIC3=1000000\nCCD16=%d\nOPTIC16=%d\n"
           "CCD7=316000\nOPTIC7=530000\nCCD18=%d\nOPTIC18=%d\n",
           (int)slot_16[0], (int)slot_16[1], (int)slot_18[0], (int)slot_18[1]);
  return file;
}

static const int32_t FLEXCOLOR_DEFAULT_SLOT_16[2] = {466000, 834000};
static const int32_t FLEXCOLOR_DEFAULT_SLOT_18[2] = {60000, 218000};

static void check_every_scale_is_safe_within(int64_t search_steps,
                                             const char* file) {
  ft_lens lens = parse_lens_or_fail(import_or_fail(file).focus_txt);
  for(double ppi = FT_CURVE_TRUSTED_MIN_SCALE_PPI; ppi <= FT_SCALE_MAX_PPI;
      ppi++) {
    int64_t ccd = 0, lens_steps = 0;
    CHECK(ft_find_optics_positions(&lens, ppi, &ccd, &lens_steps) == 0);
    CHECK(ft_are_positions_safe(ccd - search_steps, lens_steps - search_steps));
    CHECK(ft_are_positions_safe(ccd + search_steps, lens_steps + search_steps));
  }
}

static void test_flexcolors_default_points_are_safe_at_every_scale(void) {
  const char* file =
    write_focus_points(FLEXCOLOR_DEFAULT_SLOT_16, FLEXCOLOR_DEFAULT_SLOT_18);
  check_every_scale_is_safe_within(FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS,
                                   file);
  ft_lens lens = parse_lens_or_fail(import_or_fail(file).focus_txt);
  int64_t ccd = 0, lens_steps = 0;
  CHECK(ft_find_optics_positions(&lens, 6300, &ccd, &lens_steps) == 0);
  CHECK(ccd == 251069 && lens_steps == 1013777);
}

static void test_points_a_little_off_flexcolors_defaults_import(void) {
  static const int32_t higher_slot_16[2] = {467000, 834000};
  static const int32_t lower_slot_18[2] = {56000, 215000};
  check_every_scale_is_safe_within(
    FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS,
    write_focus_points(higher_slot_16, FLEXCOLOR_DEFAULT_SLOT_18));
  check_every_scale_is_safe_within(
    0, write_focus_points(FLEXCOLOR_DEFAULT_SLOT_16, lower_slot_18));
}

static void test_reference_points_are_safe_at_every_scale(void) {
  check_every_scale_is_safe_within(FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS,
                                   REFERENCE_FILE);
}

static void test_focus_point_outside_the_safe_motor_range_is_refused(void) {
  static const int32_t too_high_slot_16[2] = {476001, 834000};
  static const int32_t too_high_lens_16[2] = {466000, 1018001};
  static const int32_t lowest_slot_18[2] = {50000, 208000};
  static const int32_t too_low_ccd_18[2] = {49999, 208000};
  static const int32_t too_low_lens_18[2] = {50000, 207999};
  static const int32_t too_close_18[2] = {68001, 218000};
  check_refused(write_focus_points(too_high_slot_16, FLEXCOLOR_DEFAULT_SLOT_18),
                "motor positions file: focus point 16 (CCD 476001, OPTIC "
                "834000) is outside the safe motor range");
  check_refused(write_focus_points(too_high_lens_16, FLEXCOLOR_DEFAULT_SLOT_18),
                "motor positions file: focus point 16 (CCD 466000, OPTIC "
                "1018001) is outside the safe motor range");
  import_or_fail(write_focus_points(FLEXCOLOR_DEFAULT_SLOT_16, lowest_slot_18));
  check_refused(write_focus_points(FLEXCOLOR_DEFAULT_SLOT_16, too_low_ccd_18),
                "motor positions file: focus point 18 (CCD 49999, OPTIC "
                "208000) is outside the safe motor range");
  check_refused(write_focus_points(FLEXCOLOR_DEFAULT_SLOT_16, too_low_lens_18),
                "motor positions file: focus point 18 (CCD 50000, OPTIC "
                "207999) is outside the safe motor range");
  check_refused(write_focus_points(FLEXCOLOR_DEFAULT_SLOT_16, too_close_18),
                "motor positions file: focus point 18 (CCD 68001, OPTIC "
                "218000) is outside the safe motor range");
}

static void test_focus_points_that_fit_no_lens_are_refused(void) {
  check_refused(
    "CCD3=300000\nOPTIC3=900000\nCCD16=300000\nOPTIC16=900000\n"
    "CCD7=300000\nOPTIC7=900000\nCCD18=300000\nOPTIC18=900000\n",
    "motor positions file: the focus points fit no lens");
}

static void test_other_slots_hold_anything_flexcolor_wrote(void) {
  static char file[sizeof REFERENCE_FILE + 64];
  strcpy(file, REFERENCE_FILE);
  strcat(file, "CCD11=1\nOPTIC9=0\nCCD20=junk\nINFO6=x\n");
  ft_motor_positions_import import = import_or_fail(file);
  CHECK(strcmp(import.focus_txt, import_or_fail(REFERENCE_FILE).focus_txt) ==
        0);
}

static ft_kept_motor_positions parse_kept_or_fail(const char* focus_txt) {
  ft_lens lens;
  ft_kept_motor_positions kept;
  ft_err e = {""};
  int32_t result = ft_parse_lens_and_kept_motor_positions(
    &lens, &kept, focus_txt, strlen(focus_txt), &e);
  if(result != 0) fprintf(stderr, "focus.txt refused: %s\n", e.message);
  CHECK(result == 0);
  return kept;
}

static void check_slot(const ft_kept_motor_positions* kept, uint32_t slot,
                       int32_t ccd, int32_t optic, int32_t drum) {
  CHECK(kept->has_slot[slot]);
  CHECK(kept->slot_ccd_optic_drum_steps[slot][0] == ccd);
  CHECK(kept->slot_ccd_optic_drum_steps[slot][1] == optic);
  CHECK(kept->slot_ccd_optic_drum_steps[slot][2] == drum);
}

static void test_import_keeps_the_slots_and_info_in_focus_txt(void) {
  ft_motor_positions_import import = import_or_fail(REFERENCE_FILE);
  ft_kept_motor_positions kept = parse_kept_or_fail(import.focus_txt);
  check_slot(&kept, 0, 375666, 961601, 43000);
  check_slot(&kept, 1, 462608, 871470, 25800);
  check_slot(&kept, 3, 273600, 1000000, 592328);
  check_slot(&kept, 4, 56674, 217000, 18000);
  check_slot(&kept, 7, 316600, 530000, 143510);
  check_slot(&kept, 10, 1999401, 1768843, 1027549);
  check_slot(&kept, 16, 466453, 833910, 281940);
  check_slot(&kept, 18, 57377, 217608, 95504);
  CHECK(kept.has_slot[2] == false);
  CHECK(kept.has_slot[19] == false);
  static const char* const info[] = {"Flextight", "Precision", "II",
                                     "4.8.13",    "Mac",       "FP00804010"};
  for(uint32_t index = 0; index < 6; index++) {
    CHECK(kept.has_info[index]);
    CHECK(strcmp(kept.info[index], info[index]) == 0);
  }
}

static void test_import_keeps_only_whole_slots_and_cuts_info_to_10(void) {
  ft_motor_positions_import import = import_or_fail(
    "CCD3=273600\nOPTIC3=1000000\nCCD16=466453\nOPTIC16=833910\n"
    "CCD7=316600\nOPTIC7=530000\nCCD18=57377\nOPTIC18=217608\n"
    "DRUM18=95504\nCCD2=-5\nOPTIC2=0\nDRUM2=7\n"
    "INFO1=Flextight Precision II\nINFO2=\n");
  ft_kept_motor_positions kept = parse_kept_or_fail(import.focus_txt);
  check_slot(&kept, 18, 57377, 217608, 95504);
  check_slot(&kept, 2, -5, 0, 7);
  CHECK(kept.has_slot[3] == false);
  CHECK(kept.has_info[0] == false);
  CHECK(kept.has_info[1] && strcmp(kept.info[1], "Flextight ") == 0);
  CHECK(kept.has_info[2] && strcmp(kept.info[2], "") == 0);
}

#define LENS_LINES "film = 1468601\nw = 268105\nfl = 317836\np = 0.00034799\n"

static void check_focus_txt_refused(const char* kept_lines,
                                    const char* reason) {
  static char focus_txt[512];
  strcpy(focus_txt, LENS_LINES);
  strcat(focus_txt, kept_lines);
  ft_lens lens;
  ft_err e = {""};
  CHECK(ft_parse_lens(&lens, focus_txt, strlen(focus_txt), &e) == -1);
  if(strcmp(e.message, reason) != 0) fprintf(stderr, "got: %s\n", e.message);
  CHECK(strcmp(e.message, reason) == 0);
}

static void test_focus_txt_accepts_kept_slots_and_info_but_not_malformed(void) {
  ft_kept_motor_positions kept =
    parse_kept_or_fail(LENS_LINES
                       "slot = 19 -2147483648 2147483647 0\r\n"
                       "info = 0\ninfo=5 FP00804010\ninfo = 1  a=b #x \n");
  check_slot(&kept, 19, INT32_MIN, INT32_MAX, 0);
  CHECK(strcmp(kept.info[0], "") == 0);
  CHECK(strcmp(kept.info[5], "FP00804010") == 0);
  CHECK(strcmp(kept.info[1], " a=b #x ") == 0);
  static const char slot_reason[] =
    "focus file line 5: expected slot = 0 to 19, then CCD, OPTIC and DRUM "
    "steps";
  check_focus_txt_refused("slot = 20 1 2 3\n", slot_reason);
  check_focus_txt_refused("slot = 3 1 2\n", slot_reason);
  check_focus_txt_refused("slot = 3 1 2 3 4\n", slot_reason);
  check_focus_txt_refused("slot = 3 1 2 3.5\n", slot_reason);
  check_focus_txt_refused("slot = 3 1 2 2147483648\n", slot_reason);
  check_focus_txt_refused("slot = -1 1 2 3\n", slot_reason);
  check_focus_txt_refused("slot 3 1 2 3\n", slot_reason);
  check_focus_txt_refused("slot = 3 1 2 3\nslot = 3 1 2 3\n",
                          "focus file line 6: slot 3 twice");
  check_focus_txt_refused("info = 6 x\n",
                          "focus file line 5: expected info = 0 to 5, then "
                          "text");
  check_focus_txt_refused("info = 1x\n",
                          "focus file line 5: expected info = 0 to 5, then "
                          "text");
  check_focus_txt_refused("info = 1 Flextight P\n",
                          "focus file line 5: info longer than 10 characters");
  check_focus_txt_refused("info = 1 a\tb\n",
                          "focus file line 5: info is not printable text");
  check_focus_txt_refused("info = 2\ninfo = 2 x\n",
                          "focus file line 6: info 2 twice");
}

static void test_kept_slots_leave_the_focus_curve_alone(void) {
  ft_lens plain = parse_lens_or_fail(LENS_LINES);
  ft_lens with_kept =
    parse_lens_or_fail(LENS_LINES "slot = 3 1 2 3\ninfo = 5 FP00804010\n");
  for(double ppi = 1500; ppi <= 6300; ppi += 300) {
    int64_t plain_ccd, plain_lens, kept_ccd, kept_lens;
    CHECK(ft_find_optics_positions(&plain, ppi, &plain_ccd, &plain_lens) == 0);
    CHECK(ft_find_optics_positions(&with_kept, ppi, &kept_ccd, &kept_lens) ==
          0);
    CHECK(plain_ccd == kept_ccd && plain_lens == kept_lens);
  }
}

static const char REALISTIC_FOCUSMAP[] =
  "# focusmap 3\n"
  "# holder scale peaks offset/date/crops/miss/width/top ...\n"
  "# holder scale offset offset conf date\n"
  "# holder scale edge strips blocks mean_nm m2_nm2\n"
  "24x217 4000 offset -350 3 20261116\n"
  "24x217 4000 edge 6 120 23000 1500000000\n"
  "24x217 6300 peaks -785/20261124/5/370/312/66000 -790/20261125/5/371/312/"
  "66010 -781/20261126/5/369/311/65990 -788/20261127/5/370/312/66001 "
  "-786/20261128/5/372/313/66020 -784/20261129/5/370/312/66000 "
  "-783/20261130/5/370/312/66000 -789/20261201/5/370/312/66000\n";

typedef struct flexcolor_reads {
  uint32_t slot_reads[FT_MOTOR_POSITIONS_COLUMN_COUNT]
                     [FT_MOTOR_POSITIONS_SLOT_COUNT];
  int64_t slot_values[FT_MOTOR_POSITIONS_COLUMN_COUNT]
                     [FT_MOTOR_POSITIONS_SLOT_COUNT];
  uint32_t info_reads[FT_MOTOR_POSITIONS_SLOT_COUNT];
  char info[FT_MOTOR_POSITIONS_INFO_COUNT][256];
  uint32_t longest_line;
} flexcolor_reads;

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static uint32_t slot_number_before_equals_like_flexcolor(const char* line,
                                                         const char* equals) {
  if(equals - line >= 2 && is_digit(equals[-2]) && is_digit(equals[-1])) {
    return (uint32_t)((equals[-2] - '0') * 10 + (equals[-1] - '0'));
  }
  if(equals - line >= 1 && is_digit(equals[-1])) {
    return (uint32_t)(equals[-1] - '0');
  }
  return 0;
}

static void read_like_flexcolor(const char* text, flexcolor_reads* reads) {
  static const char* const keys[] = {"CCD", "OPTIC", "DRUM"};
  memset(reads, 0, sizeof *reads);
  while(*text != '\0') {
    size_t length = strcspn(text, "\r\n");
    char line[1024];
    CHECK(length < sizeof line);
    memcpy(line, text, length);
    line[length] = '\0';
    if(length > reads->longest_line) reads->longest_line = (uint32_t)length;
    text += length;
    if(*text != '\0') text++;
    const char* equals = strchr(line, '=');
    if(equals == NULL) continue;
    uint32_t slot = slot_number_before_equals_like_flexcolor(line, equals);
    if(slot >= FT_MOTOR_POSITIONS_SLOT_COUNT) continue;
    for(uint32_t column = 0; column < FT_MOTOR_POSITIONS_COLUMN_COUNT;
        column++) {
      if(strncmp(line, keys[column], strlen(keys[column])) == 0) {
        reads->slot_reads[column][slot]++;
        reads->slot_values[column][slot] = atoll(equals + 1);
      }
    }
    if(strncmp(line, "INFO", 4) == 0) {
      reads->info_reads[slot]++;
      if(slot < FT_MOTOR_POSITIONS_INFO_COUNT) {
        strcpy(reads->info[slot], equals + 1);
      }
    }
  }
}

static char g_exported[1 << 16];

static const char* export_or_fail(const char* focus_txt, const char* focusmap,
                                  const char* scanner_id) {
  ft_motor_positions_export_input input = {focus_txt,  strlen(focus_txt),
                                           focusmap,   strlen(focusmap),
                                           scanner_id, strlen(scanner_id)};
  size_t capacity = ft_motor_positions_export_capacity(
    input.focus_txt_length_bytes, input.focusmap_length_bytes);
  CHECK(capacity <= sizeof g_exported);
  ft_motor_positions_export exported;
  ft_err e = {""};
  int32_t result =
    ft_export_motor_positions(&input, g_exported, capacity, &exported, &e);
  if(result != 0) fprintf(stderr, "export refused: %s\n", e.message);
  CHECK(result == 0);
  CHECK(exported.file_length_bytes == strlen(g_exported));
  return g_exported;
}

static void check_read_slot(const flexcolor_reads* reads, uint32_t slot,
                            int64_t ccd, int64_t optic, int64_t drum,
                            int64_t tolerance_steps) {
  CHECK(llabs(reads->slot_values[0][slot] - ccd) <= tolerance_steps);
  CHECK(llabs(reads->slot_values[1][slot] - optic) <= tolerance_steps);
  CHECK(reads->slot_values[2][slot] == drum);
}

static void check_flexcolor_reads_every_slot_and_info_once(
  const flexcolor_reads* reads) {
  for(uint32_t slot = 0; slot < FT_MOTOR_POSITIONS_SLOT_COUNT; slot++) {
    for(uint32_t column = 0; column < FT_MOTOR_POSITIONS_COLUMN_COUNT;
        column++) {
      CHECK(reads->slot_reads[column][slot] == 1);
    }
    CHECK(reads->info_reads[slot] ==
          (slot < FT_MOTOR_POSITIONS_INFO_COUNT ? 1u : 0u));
  }
}

static void test_export_without_kept_slots_uses_flexcolors_defaults(void) {
  flexcolor_reads reads;
  read_like_flexcolor(export_or_fail("", "", "FP00804010"), &reads);
  check_flexcolor_reads_every_slot_and_info_once(&reads);
  check_read_slot(&reads, 0, 0, 0, 0, 0);
  check_read_slot(&reads, 1, 461200, 875800, 25800, 0);
  check_read_slot(&reads, 2, 399600, 655700, 25800, 0);
  check_read_slot(&reads, 4, 60000, 218000, 18000, 0);
  check_read_slot(&reads, 5, 399600, 655700, 25800, 0);
  check_read_slot(&reads, 6, 316000, 530000, 25800, 0);
  check_read_slot(&reads, 8, 299500, 1000000, 43000, 0);
  check_read_slot(&reads, 9, 0, 0, 0, 0);
  check_read_slot(&reads, 15, 0, 0, 4000, 0);
  check_read_slot(&reads, 17, 0, 0, 0, 0);
  check_read_slot(&reads, 19, 0, 0, 0, 0);
  check_read_slot(&reads, 3, 305389, 992198, 576000, 1);
  check_read_slot(&reads, 18, 32172, 188083, 96000, 1);
  CHECK(reads.slot_values[2][16] == 280000);
  CHECK(reads.slot_values[2][7] == 144000);
  for(uint32_t index = 0; index < 5; index++) {
    CHECK(strcmp(reads.info[index], "") == 0);
  }
  CHECK(strcmp(reads.info[5], "FP00804010") == 0);
}

static void test_export_with_kept_slots_writes_them_back(void) {
  ft_motor_positions_import import = import_or_fail(REFERENCE_FILE);
  flexcolor_reads reads;
  read_like_flexcolor(export_or_fail(import.focus_txt, "", "FP99999999"),
                      &reads);
  check_flexcolor_reads_every_slot_and_info_once(&reads);
  check_read_slot(&reads, 0, 375666, 961601, 43000, 0);
  check_read_slot(&reads, 1, 462608, 871470, 25800, 0);
  check_read_slot(&reads, 2, 399600, 655700, 25800, 0);
  check_read_slot(&reads, 10, 1999401, 1768843, 1027549, 0);
  check_read_slot(&reads, 3, 301831, 991703, 576000, 1);
  CHECK(reads.slot_values[2][16] == 280000);
  static const char* const info[] = {"Flextight", "Precision", "II",
                                     "4.8.13",    "Mac",       "FP99999999"};
  for(uint32_t index = 0; index < 6; index++) {
    CHECK(strcmp(reads.info[index], info[index]) == 0);
  }
}

static void test_export_keeps_the_imported_scanner_id_only_when_none_known(
  void) {
  ft_motor_positions_import import = import_or_fail(REFERENCE_FILE);
  flexcolor_reads reads;
  read_like_flexcolor(export_or_fail(import.focus_txt, "", ""), &reads);
  CHECK(strcmp(reads.info[5], "FP00804010") == 0);
  read_like_flexcolor(export_or_fail(import.focus_txt, "", "FP00000001"),
                      &reads);
  CHECK(strcmp(reads.info[5], "FP00000001") == 0);
}

static void test_export_cuts_the_scanner_id_to_10_characters(void) {
  flexcolor_reads reads;
  read_like_flexcolor(export_or_fail("", "", "FP008040101234"), &reads);
  CHECK(strcmp(reads.info[5], "FP00804010") == 0);
}

static const char AWKWARD_FOCUS_TXT[] =
  "# motor positions file FP00804010\n" LENS_LINES
  "correct = 1500 -4778\n"
  "slot = 1 462608 871470 25800\n"
  "info = 1 a=b %41 \n"
  "  # 3=4 100%=done\r\n"
  "info = 5 FP00804010";

static void check_vds_lines_are_safe_for_flexcolor(const char* exported) {
  const char* line = exported;
  while(*line != '\0') {
    size_t length = strcspn(line, "\n");
    CHECK(length <= 250);
    CHECK(strncmp(line, "CCD", 3) == 0 ||
          strncmp(line, "OPTIC", 5) == 0 ||
          strncmp(line, "DRUM", 4) == 0 ||
          strncmp(line, "INFO", 4) == 0 ||
          strncmp(line, "VDS ", 4) == 0 ||
          length == 0);
    if(strncmp(line, "INFO", 4) == 0) {
      const char* equals = memchr(line, '=', length);
      CHECK(equals != NULL && (size_t)(line + length - equals - 1) <= 10);
    }
    if(strncmp(line, "VDS ", 4) == 0) {
      for(size_t position = 1; position < length; position++) {
        CHECK(line[position] != '=' || is_digit(line[position - 1]) == false);
        CHECK(line[position] != '\r');
      }
    }
    line += length;
    if(*line == '\n') line++;
  }
}

static void test_export_obeys_flexcolors_reader_limits(void) {
  static char long_focusmap[4096];
  strcpy(long_focusmap, REALISTIC_FOCUSMAP);
  for(uint32_t i = 0; i < 300; i++) strcat(long_focusmap, "7=");
  strcat(long_focusmap, "\n");
  const char* exported =
    export_or_fail(AWKWARD_FOCUS_TXT, long_focusmap, "FP00804010");
  check_vds_lines_are_safe_for_flexcolor(exported);
  flexcolor_reads reads;
  read_like_flexcolor(exported, &reads);
  check_flexcolor_reads_every_slot_and_info_once(&reads);
  CHECK(reads.longest_line <= 250);
}

static void check_round_trip(const char* focus_txt, const char* focusmap) {
  const char* exported = export_or_fail(focus_txt, focusmap, "FP00804010");
  ft_motor_positions_import import;
  static char carried_focusmap[1 << 16];
  ft_err e = {""};
  int32_t result =
    ft_import_motor_positions(exported, strlen(exported), &import,
                              carried_focusmap, sizeof carried_focusmap, &e);
  if(result != 0) fprintf(stderr, "import refused: %s\n", e.message);
  CHECK(result == 0);
  CHECK(import.carries_focusmap);
  CHECK(strcmp(import.focus_txt, focus_txt) == 0);
  CHECK(strcmp(carried_focusmap, focusmap) == 0);
  CHECK(strcmp(import.scanner_id_or_empty, "FP00804010") == 0);
}

static void test_export_then_import_gives_back_the_texts_byte_for_byte(void) {
  check_round_trip(import_or_fail(REFERENCE_FILE).focus_txt,
                   REALISTIC_FOCUSMAP);
  check_round_trip(AWKWARD_FOCUS_TXT, REALISTIC_FOCUSMAP);
  check_round_trip("", "");
  check_round_trip(LENS_LINES, "# focusmap 3\n\n\n  trailing  ");
  static char long_line[2048];
  for(uint32_t i = 0; i < 400; i++) strcat(long_line, "1=%\r");
  check_round_trip(LENS_LINES, long_line);
}

static void test_import_of_a_flexcolor_file_carries_no_focusmap(void) {
  ft_motor_positions_import import;
  char carried_focusmap[16] = "untouched";
  ft_err e = {""};
  CHECK(ft_import_motor_positions(REFERENCE_FILE, strlen(REFERENCE_FILE),
                                  &import, carried_focusmap,
                                  sizeof carried_focusmap, &e) == 0);
  CHECK(import.carries_focusmap == false);
  CHECK(strcmp(carried_focusmap, "") == 0);
}

static void test_broken_vds_lines_are_refused(void) {
  check_refused("VDS export 1\nVDS focus.txt film %3 = 1\n",
                "motor positions file line 2: bad % escape");
  check_refused("VDS export 1\nVDS focus.txt%41\n",
                "motor positions file line 2: unknown VDS line");
  check_refused("VDS export 1\nVDS dmax.txt 6300\n",
                "motor positions file line 2: unknown VDS line");
  check_refused("VDS focus.txt film = 1\n",
                "motor positions file: VDS lines without \"VDS export 1\"");
}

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

static void test_page_in_the_scanner_gives_the_curve_of_the_exported_file(
  void) {
  page_text page = make_reference_page();
  ft_motor_positions_page read;
  CHECK(ft_read_motor_positions_page((const uint8_t*)page.bytes, 0x222, &read));
  CHECK(strcmp(read.scanner_id, "FP00804010") == 0);
  CHECK(read.has_slot[10] == false);
  char focus_txt[2048];
  size_t length = 0;
  ft_err e = {""};
  CHECK(ft_make_focus_txt_of_motor_positions_page(
          &read, focus_txt, sizeof focus_txt, &length, &e) == 0);
  CHECK(length == strlen(focus_txt));
  CHECK(strncmp(focus_txt,
                "# motor positions in scanner FP00804010\nfilm = ", 47) == 0);
  CHECK(strstr(focus_txt, "slot = 7 316600 530000 143510\n") != NULL);
  CHECK(lenses_are_equal(focus_txt, import_or_fail(REFERENCE_FILE).focus_txt));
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
    "motor positions file: focus point 7 (CCD 0, OPTIC 0) is outside the "
    "safe motor range");
  check_page_with_slot_refused(
    7, " 3166x0, 530000, 143510,",
    "motor positions file: focus point 7 has no CCD");
}

#define DOES_NOT_FIT(slot, ppi)                                   \
  "motor positions file: focus point " slot " is stored for " ppi \
  " ppi "                                                         \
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
  ft_motor_positions_page read;
  char focus_txt[2048];
  size_t length = 0;
  ft_err e = {""};
  CHECK(ft_read_motor_positions_page((const uint8_t*)page.bytes, 0x222, &read));
  CHECK(ft_make_focus_txt_of_motor_positions_page(
          &read, focus_txt, sizeof focus_txt, &length, &e) == 0);
}

int main(void) {
  test_page_with_a_wrong_digit_in_a_focus_point_is_refused();
  test_page_with_flexcolors_defaults_is_accepted();
  test_page_in_the_scanner_gives_the_curve_of_the_exported_file();
  test_page_flexcolor_did_not_write_is_refused();
  test_page_without_a_usable_focus_point_is_refused();
  test_reference_file_gives_flexcolors_curve_within_one_step();
  test_scanner_id_is_info5();
  test_crlf_file_imports_like_lf();
  test_line_order_info_and_trailing_text_do_not_matter();
  test_missing_focus_point_is_refused();
  test_repeated_key_is_refused();
  test_value_that_is_not_a_whole_number_is_refused();
  test_flexcolors_default_points_are_safe_at_every_scale();
  test_points_a_little_off_flexcolors_defaults_import();
  test_reference_points_are_safe_at_every_scale();
  test_focus_point_outside_the_safe_motor_range_is_refused();
  test_focus_points_that_fit_no_lens_are_refused();
  test_other_slots_hold_anything_flexcolor_wrote();
  test_import_keeps_the_slots_and_info_in_focus_txt();
  test_import_keeps_only_whole_slots_and_cuts_info_to_10();
  test_focus_txt_accepts_kept_slots_and_info_but_not_malformed();
  test_kept_slots_leave_the_focus_curve_alone();
  test_export_without_kept_slots_uses_flexcolors_defaults();
  test_export_with_kept_slots_writes_them_back();
  test_export_keeps_the_imported_scanner_id_only_when_none_known();
  test_export_cuts_the_scanner_id_to_10_characters();
  test_export_obeys_flexcolors_reader_limits();
  test_export_then_import_gives_back_the_texts_byte_for_byte();
  test_import_of_a_flexcolor_file_carries_no_focusmap();
  test_broken_vds_lines_are_refused();
  return TEST_DONE();
}
