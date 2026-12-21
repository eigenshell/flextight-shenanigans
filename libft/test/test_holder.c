/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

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
  return TEST_DONE();
}
