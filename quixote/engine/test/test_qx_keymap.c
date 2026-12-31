/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_keymap.h"
#include "test/ftest.h"

static qx_json* keymap;

static const qx_json* map_of(const char* map, const char* preset) {
  return qx_json_get(qx_json_get(keymap, map), preset);
}

static const qx_json* entry_of(const char* map, const char* preset,
                               const char* key) {
  return qx_json_get(map_of(map, preset), key);
}

static void test_qwerty_is_the_first_preset_the_default(void) {
  const qx_json* presets = qx_json_get(keymap, "presets");
  CHECK(presets->count == 2 && qx_json_string_is(presets->first, "qwerty"));
  CHECK(qx_json_string_is(presets->last, "dvorak"));
}

static void test_dvorak_colour_and_turn_keys_sit_where_qwertys_do(void) {
  static const char* const QWERTY_THEN_DVORAK_AT_THE_SAME_PLACE[][2] = {
    {"q", "'"}, {"a", "a"}, {"w", ","}, {"s", "o"}, {"e", "."},
    {"d", "e"}, {"r", "p"}, {"f", "u"}, {"t", "y"}, {"g", "i"},
  };
  for(size_t i = 0; i < 10; i++) {
    const qx_json* qwerty =
      entry_of("keys", "qwerty", QWERTY_THEN_DVORAK_AT_THE_SAME_PLACE[i][0]);
    const qx_json* dvorak =
      entry_of("keys", "dvorak", QWERTY_THEN_DVORAK_AT_THE_SAME_PLACE[i][1]);
    CHECK(qwerty != NULL && dvorak != NULL);
    CHECK(strcmp(qwerty->string, dvorak->string) == 0);
  }
  CHECK(qx_json_string_is(entry_of("keys", "qwerty", "q"), "d+"));
  CHECK(entry_of("keys", "dvorak", "q") == NULL);
}

static void test_a_dvorak_keys_shifted_symbol_does_what_the_key_does(void) {
  CHECK(qx_json_string_is(entry_of("keys", "dvorak", "\""), "d+"));
  CHECK(qx_json_string_is(entry_of("keys", "dvorak", "<"), "c+"));
  CHECK(qx_json_string_is(entry_of("keys", "dvorak", ">"), "m+"));
}

static void test_common_keys_are_in_both_presets_lower_cased(void) {
  CHECK(qx_json_string_is(entry_of("keys", "dvorak", "arrowleft"), "prev"));
  CHECK(qx_json_string_is(entry_of("keys", "qwerty", "0"), "reset"));
  CHECK(map_of("keys", "qwerty")->count == 28);
  CHECK(entry_of("keys", "qwerty", "ctrl") == NULL);
}

static void test_the_0_key_comes_first_as_object_keys_lists_it(void) {
  CHECK(strcmp(map_of("keys", "qwerty")->first->key, "0") == 0);
}

static void test_ctrl_shift_z_is_the_capital_z_with_ctrl_held(void) {
  CHECK(qx_json_string_is(entry_of("ctrl", "dvorak", "Z"), "redo-edit"));
  CHECK(qx_json_string_is(entry_of("ctrl", "qwerty", "z"), "undo-edit"));
}

static void test_hints_name_arrows_and_enter_and_spell_out_ctrl(void) {
  CHECK(qx_json_string_is(entry_of("hint", "qwerty", "prev"), "\xe2\x86\x90"));
  CHECK(qx_json_string_is(entry_of("hint", "qwerty", "confirm"), "Enter"));
  CHECK(
    qx_json_string_is(entry_of("hint", "qwerty", "redo-edit"), "Ctrl+Shift+Z"));
}

static void test_a_hint_is_the_actions_first_key(void) {
  CHECK(qx_json_string_is(entry_of("hint", "dvorak", "c+"), ","));
  CHECK(qx_json_string_is(entry_of("hint", "qwerty", "keys"), "?"));
}

static void test_dialog_rows_are_in_dialog_order_with_every_spelling(void) {
  char* rows = qx_json_to_text(map_of("rows", "dvorak"));
  static const char DVORAK_FIRST[] =
    "[[[\",\",\"<\"],\"C +\"],[[\"O\"],\"C \xe2\x88\x92\"],";
  CHECK(strncmp(rows, DVORAK_FIRST, sizeof DVORAK_FIRST - 1) == 0);
  CHECK(strstr(rows, "[[\"Arrowleft\"],\"previous frame\"]") != NULL);
  CHECK(strstr(rows, "[[\"?\",\"/\"],\"this keymap\"]") != NULL);
  CHECK(strstr(rows, "[[\"Ctrl+Z\"],\"undo last edit\"]") != NULL);
  CHECK(strstr(rows, "[[\"0\"],\"reset C/M/Y/D\"]") != NULL);
  free(rows);
  CHECK(map_of("rows", "qwerty")->count == 29);
}

int main(void) {
  char* text = qx_keymap_json();
  CHECK(text != NULL);
  keymap = qx_json_parse(text, strlen(text), NULL);
  CHECK(keymap != NULL);
  test_qwerty_is_the_first_preset_the_default();
  test_dvorak_colour_and_turn_keys_sit_where_qwertys_do();
  test_a_dvorak_keys_shifted_symbol_does_what_the_key_does();
  test_common_keys_are_in_both_presets_lower_cased();
  test_the_0_key_comes_first_as_object_keys_lists_it();
  test_ctrl_shift_z_is_the_capital_z_with_ctrl_held();
  test_hints_name_arrows_and_enter_and_spell_out_ctrl();
  test_a_hint_is_the_actions_first_key();
  test_dialog_rows_are_in_dialog_order_with_every_spelling();
  qx_json_free(keymap);
  free(text);
  return TEST_DONE();
}
