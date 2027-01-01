/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_holder_code.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define LABEL_24X217 "24x36x6 with borders - 25.2 x 226.8 mm"

static const char* const GOOD_3X6X6 =
  "{\"label\":\"x\",\"ppi\":266.6667,\"end_mm\":188.5,\"width_mm\":57.6}";

static int32_t read_text(const char* id, const char* text, char* reason) {
  ft_holder holder;
  return ft_read_holder_definition(id, text, strlen(text), &holder, reason);
}

static void test_repo_files_are_valid(void) {
  load_repo_holders();
  const ft_holder* narrow = ft_find_holder("24x217");
  const ft_holder* wide = ft_find_holder("3x6x6");
  CHECK(narrow != NULL && wide != NULL);
  CHECK(strcmp(narrow->id, "24x217") == 0);
  CHECK(strcmp(narrow->label, LABEL_24X217) == 0);
  CHECK(narrow->ppi == 525 && narrow->end_mm == 232 && narrow->width_mm == 32);
  CHECK(strcmp(wide->label, "3x6x6 / 4x645 - 57.6 x 189 mm") == 0);
  CHECK_NEAR(wide->ppi, 266.6667, 1e-4);
  CHECK(wide->end_mm == 188.5 && wide->width_mm == 57.6);
}

typedef struct refusal {
  const char* id;
  const char* text;
  const char* reason;
} refusal;

static const refusal REFUSALS[] = {
  {"a1", "no", "holder definition a1: not a JSON object"},
  {"a2", "{\"label\":\"x\",\"end_mm\":100,\"width_mm\":30}",
   "holder definition a2: missing ppi"},
  {"a3", "{\"label\":\"x\",\"ppi\":300,\"width_mm\":30}",
   "holder definition a3: missing end_mm"},
  {"a4",
   "{\"label\":\"x\",\"ppi\":300,\"end_mm\":100,\"width_mm\":30,\"end\":1}",
   "holder definition a4: unknown key end"},
  {"a5", "{\"label\":\"x\",\"ppi\":100,\"end_mm\":100,\"width_mm\":30}",
   "holder definition a5: ppi 100 under 125"},
  {"a6", "{\"label\":\"x\",\"ppi\":600,\"end_mm\":100,\"width_mm\":30}",
   "holder definition a6: ppi 600 over 525"},
  {"a7", "{\"label\":\"x\",\"ppi\":300,\"end_mm\":32,\"width_mm\":30}",
   "holder definition a7: end_mm 32 not over 32"},
  {"a8", "{\"label\":\"x\",\"ppi\":300,\"end_mm\":232.1,\"width_mm\":30}",
   "holder definition a8: end_mm 232.1 over 232"},
  {"a9", "{\"label\":\"x\",\"ppi\":300,\"end_mm\":100,\"width_mm\":0}",
   "holder definition a9: width_mm 0 not over 0"},
  {"b1", "{\"label\":5,\"ppi\":300,\"end_mm\":100,\"width_mm\":30}",
   "holder definition b1: label is not a string"},
  {"b2", "{\"label\":\"x\",\"ppi\":\"3\",\"end_mm\":100,\"width_mm\":30}",
   "holder definition b2: ppi is not a number"},
  {"b3", "{\"label\":\"x\",\"label\":\"y\",\"ppi\":300}",
   "holder definition b3: label given twice"},
  {"b4", "{\"label\":\"x\",\"ppi\":300,\"end_mm\":100,\"width_mm\":30,}",
   "holder definition b4: not valid JSON"},
  {"b5", "{\"label\":\"x\",\"ppi\":300,\"end_mm\":100,\"width_mm\":30} x",
   "holder definition b5: not valid JSON"},
  {"b6", "{\"label\":\"x\",\"ppi\":-3,\"end_mm\":100,\"width_mm\":30}",
   "holder definition b6: not valid JSON"},
};

static void test_each_rule_refuses_with_its_reason(void) {
  char reason[FT_HOLDER_REASON_MAX];
  for(size_t index = 0; index < sizeof REFUSALS / sizeof REFUSALS[0]; index++) {
    CHECK(read_text(REFUSALS[index].id, REFUSALS[index].text, reason) == -1);
    CHECK(strcmp(reason, REFUSALS[index].reason) == 0);
  }
}

static void test_a_label_over_the_limit_is_refused(void) {
  char text[200];
  char reason[FT_HOLDER_REASON_MAX];
  memset(text, 'x', sizeof text);
  memcpy(text, "{\"label\":\"", 10);
  strcpy(text + 10 + FT_HOLDER_LABEL_MAX,
         "\",\"ppi\":300,\"end_mm\":100,\"width_mm\":30}");
  CHECK(read_text("long", text, reason) == -1);
  CHECK(strcmp(reason, "holder definition long: label is too long") == 0);
}

static void test_wrong_but_legal_length_passes(void) {
  char reason[FT_HOLDER_REASON_MAX];
  ft_holder holder;
  const char* text =
    "{\"label\":\"x\",\"ppi\":266.6667,\"end_mm\":210,\"width_mm\":57.6}";
  CHECK(ft_read_holder_definition("3x6x6", text, strlen(text), &holder,
                                  reason) == 0);
  CHECK(holder.end_mm == 210);
  CHECK(reason[0] == 0);
}

static void test_whitespace_and_escapes_are_read(void) {
  char reason[FT_HOLDER_REASON_MAX];
  ft_holder holder;
  const char* text =
    "\n{ \"width_mm\" : 30 ,\n\"end_mm\":100, \"ppi\":300,\n"
    "\"label\":\"a \\\"b\\\" \\\\ \\/\" }\n";
  CHECK(ft_read_holder_definition("x", text, strlen(text), &holder, reason) ==
        0);
  CHECK(strcmp(holder.label, "a \"b\" \\ /") == 0);
}

static void test_invalid_holders_stay_listed(void) {
  const char* good = GOOD_3X6X6;
  const char* broken = "{\"label\":\"x\"}";
  ft_holder_file files[] = {
    {"zz.json", (const uint8_t*)broken, strlen(broken)},
    {"notes.txt", (const uint8_t*)good, strlen(good)},
    {"aa.json", (const uint8_t*)good, strlen(good)},
  };
  char reason[FT_HOLDER_REASON_MAX];
  size_t length = 0;
  CHECK(ft_load_holders(files, 3) == 0);
  CHECK(strcmp(ft_get_holder_id_at(0), "aa") == 0);
  CHECK(strcmp(ft_get_holder_id_at(1), "zz") == 0);
  CHECK(ft_get_holder_id_at(2) == NULL);
  CHECK(ft_find_holder("aa") != NULL);
  CHECK(ft_find_holder("zz") == NULL);
  CHECK(ft_find_holder("notes") == NULL);
  CHECK(ft_check_holder("aa", reason) == 0);
  CHECK(ft_check_holder("zz", reason) == -1);
  CHECK(strcmp(reason, "holder definition zz: missing ppi") == 0);
  CHECK(ft_check_holder("nope", reason) == -1);
  CHECK(strcmp(reason, "holder definition nope: unknown") == 0);
  CHECK(ft_get_holder_text("zz", &length) == files[0].bytes);
  CHECK(length == strlen(broken));
  CHECK(ft_get_holder_text("nope", &length) == NULL);
}

static void test_too_many_files_are_refused(void) {
  ft_holder_file files[FT_HOLDER_COUNT_MAX + 1];
  char names[FT_HOLDER_COUNT_MAX + 1][16];
  for(uint32_t index = 0; index <= FT_HOLDER_COUNT_MAX; index++) {
    names[index][0] = 'h';
    names[index][1] = (char)('a' + index);
    strcpy(names[index] + 2, ".json");
    files[index].name = names[index];
    files[index].bytes = (const uint8_t*)GOOD_3X6X6;
    files[index].length = strlen(GOOD_3X6X6);
  }
  CHECK(ft_load_holders(files, FT_HOLDER_COUNT_MAX) == 0);
  CHECK(ft_load_holders(files, FT_HOLDER_COUNT_MAX + 1) == -1);
}

static void test_a_refused_load_keeps_the_holders_loaded_before(void) {
  ft_holder_file kept = {"kept.json", (const uint8_t*)GOOD_3X6X6,
                         strlen(GOOD_3X6X6)};
  ft_holder_file many[FT_HOLDER_COUNT_MAX + 1];
  char names[FT_HOLDER_COUNT_MAX + 1][16];
  for(uint32_t index = 0; index <= FT_HOLDER_COUNT_MAX; index++) {
    names[index][0] = 'h';
    names[index][1] = (char)('a' + index);
    strcpy(names[index] + 2, ".json");
    many[index] = kept;
    many[index].name = names[index];
  }
  CHECK(ft_load_holders(&kept, 1) == 0);
  CHECK(ft_load_holders(many, FT_HOLDER_COUNT_MAX + 1) == -1);
  CHECK(strcmp(ft_get_holder_id_at(0), "kept") == 0);
  CHECK(ft_get_holder_id_at(1) == NULL);
  CHECK(ft_find_holder("kept") != NULL);
}

static void test_an_id_twice_is_refused_and_loads_nothing(void) {
  const char* other = "{\"label\":\"x\"}";
  ft_holder_file kept = {"kept.json", (const uint8_t*)GOOD_3X6X6,
                         strlen(GOOD_3X6X6)};
  ft_holder_file twice[] = {
    {"aa.json", (const uint8_t*)GOOD_3X6X6, strlen(GOOD_3X6X6)},
    {"bb.json", (const uint8_t*)GOOD_3X6X6, strlen(GOOD_3X6X6)},
    {"aa.json", (const uint8_t*)other, strlen(other)},
  };
  CHECK(ft_load_holders(&kept, 1) == 0);
  CHECK(ft_load_holders(twice, 3) == -1);
  CHECK(strcmp(ft_get_holder_id_at(0), "kept") == 0);
  CHECK(ft_get_holder_id_at(1) == NULL);
  CHECK(ft_find_holder("aa") == NULL);
  CHECK(ft_load_holders(twice, 2) == 0);
  CHECK(strcmp(ft_get_holder_id_at(1), "bb") == 0);
}

static void test_file_names(void) {
  CHECK(ft_is_holder_file_name("3x6x6.json"));
  CHECK(!ft_is_holder_file_name(".x.json"));
  CHECK(!ft_is_holder_file_name("a b.json"));
  CHECK(!ft_is_holder_file_name("3x6x6.txt"));
  CHECK(!ft_is_holder_file_name(".json"));
  CHECK(!ft_is_holder_file_name(NULL));
  CHECK(ft_is_holder_file_name("abcdefghijklmnopqrstuvwxyz01234.json"));
  CHECK(!ft_is_holder_file_name("abcdefghijklmnopqrstuvwxyz012345.json"));
}

static void test_every_paired_code_has_a_valid_definition(void) {
  uint16_t code;
  uint32_t seen = 0;
  load_repo_holders();
  for(uint32_t index = 0; ft_get_holder_code_pair_at(index, &code) != NULL;
      index++) {
    CHECK(ft_find_holder(ft_get_holder_code_pair_at(index, &code)) != NULL);
    seen++;
  }
  CHECK(seen == 2);
}

static const ft_holder* narrow_holder(void) {
  load_repo_holders();
  return ft_find_holder("24x217");
}

static const ft_holder* wide_holder(void) {
  load_repo_holders();
  return ft_find_holder("3x6x6");
}

static void test_scale_ceiling_comes_from_the_width(void) {
  CHECK(ft_get_holder_scale_ceiling_ppi(narrow_holder()) == 6300.0);
  CHECK(ft_get_holder_scale_ceiling_ppi(wide_holder()) == 3524.0);
}

static void test_across_offset_is_the_16_mm_centre_line(void) {
  CHECK_NEAR(ft_get_holder_across_offset_mm(narrow_holder()), 0.0, 1e-12);
  CHECK_NEAR(ft_get_holder_across_offset_mm(wide_holder()), -12.8, 1e-12);
  CHECK(ft_get_holder_across_offset_um(narrow_holder()) == 0);
  CHECK(ft_get_holder_across_offset_um(wide_holder()) == -12800);
  CHECK(ft_get_holder_width_um(narrow_holder()) == 32000);
  CHECK(ft_get_holder_width_um(wide_holder()) == 57600);
  CHECK(ft_get_holder_end_um(narrow_holder()) == 232000);
  CHECK(ft_get_holder_end_um(wide_holder()) == 188500);
}

static void test_holder_mapping_adds_the_offset(void) {
  double first, last;
  CHECK(ft_get_ccd_pixel_from_holder_mm(narrow_holder(), 10, 6000,
                                        FT_DEFAULT_CCD_CENTRE_PIXEL) ==
        ft_get_ccd_pixel_from_mm(10, 6000, FT_DEFAULT_CCD_CENTRE_PIXEL));
  CHECK_NEAR(ft_get_ccd_pixel_from_holder_mm(wide_holder(), 0, 3000,
                                             FT_DEFAULT_CCD_CENTRE_PIXEL),
             633.930, 1e-3);
  ft_get_holder_ccd_reach_mm(wide_holder(), 3460, 1,
                             FT_DEFAULT_CCD_CENTRE_PIXEL, &first, &last);
  CHECK_NEAR(first, 0.369, 1e-3);
  CHECK_NEAR(last, 59.039, 1e-3);
  ft_get_holder_ccd_reach_mm(wide_holder(), 3524, 1,
                             FT_DEFAULT_CCD_CENTRE_PIXEL, &first, &last);
  CHECK_NEAR(first, 0.902, 1e-3);
  CHECK_NEAR(last, 58.507, 1e-3);
}

static void test_which_ppis_a_holder_can_scan(void) {
  static const double SCANNABLE[] = {1220, 1730, 2450, 3000, 3460, 525, 3524};
  static const double TOO_FINE[] = {4000, 4800, 6300, 3525};
  for(size_t index = 0; index < sizeof SCANNABLE / sizeof SCANNABLE[0];
      index++) {
    CHECK(ft_can_holder_scan_ppi(wide_holder(), SCANNABLE[index]));
  }
  for(size_t index = 0; index < sizeof TOO_FINE / sizeof TOO_FINE[0]; index++) {
    CHECK(!ft_can_holder_scan_ppi(wide_holder(), TOO_FINE[index]));
  }
  for(uint32_t index = 0; index < ft_listed_ppi_count; index++) {
    CHECK(ft_can_holder_scan_ppi(narrow_holder(), ft_listed_ppis[index]));
  }
  CHECK(ft_get_holder_highest_listed_ppi(wide_holder()) == 3460);
  CHECK(ft_get_holder_highest_listed_ppi(narrow_holder()) == 6300);
}

static void test_validator_refuses_a_width_too_wide_to_scan(void) {
  char reason[FT_HOLDER_REASON_MAX];
  const char* too_wide =
    "{\"label\":\"x\",\"ppi\":125,\"end_mm\":100,\"width_mm\":136}";
  const char* widest =
    "{\"label\":\"x\",\"ppi\":125,\"end_mm\":100,\"width_mm\":135.3}";
  CHECK(read_text("w1", too_wide, reason) == -1);
  CHECK(strcmp(reason, "holder definition w1: width_mm 136 over 135.3") == 0);
  CHECK(read_text("w2", widest, reason) == 0);
}

static void test_validator_refuses_a_preview_scale_over_the_ceiling(void) {
  char reason[FT_HOLDER_REASON_MAX];
  const char* too_fine =
    "{\"label\":\"x\",\"ppi\":300,\"end_mm\":188.5,\"width_mm\":57.6}";
  CHECK(read_text("3x6x6", too_fine, reason) == -1);
  CHECK(strcmp(reason,
               "holder definition 3x6x6: preview scale 3600 over 3524") == 0);
  CHECK(read_text("3x6x6", GOOD_3X6X6, reason) == 0);
}

int main(void) {
  test_repo_files_are_valid();
  test_each_rule_refuses_with_its_reason();
  test_a_label_over_the_limit_is_refused();
  test_wrong_but_legal_length_passes();
  test_whitespace_and_escapes_are_read();
  test_invalid_holders_stay_listed();
  test_too_many_files_are_refused();
  test_a_refused_load_keeps_the_holders_loaded_before();
  test_an_id_twice_is_refused_and_loads_nothing();
  test_file_names();
  test_every_paired_code_has_a_valid_definition();
  test_scale_ceiling_comes_from_the_width();
  test_across_offset_is_the_16_mm_centre_line();
  test_holder_mapping_adds_the_offset();
  test_which_ppis_a_holder_can_scan();
  test_validator_refuses_a_width_too_wide_to_scan();
  test_validator_refuses_a_preview_scale_over_the_ceiling();
  return TEST_DONE();
}
