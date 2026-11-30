/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_keymap: the review's presets as the old review.js made them (its
 * KEYMAPS, keyFor and keymap dialog, checked equal map for map). */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_keymap.h"
#include "test/ftest.h"

/* the text of value[part][preset][key], or NULL */
static const qx_json* at(const qx_json* value, const char* part,
                         const char* preset, const char* key) {
  const qx_json* p = qx_json_get(qx_json_get(value, part), preset);
  return key != NULL ? qx_json_get(p, key) : p;
}

static void test_presets(void) {
  char* text = qx_keymap_json();
  CHECK(text != NULL);
  qx_json* keymap = qx_json_parse(text, strlen(text), NULL);
  CHECK(keymap != NULL);
  const qx_json* presets = qx_json_get(keymap, "presets");
  CHECK(presets->count == 2 && qx_json_string_is(presets->first, "qwerty"));
  CHECK(qx_json_string_is(presets->last, "dvorak"));

  /* the same physical block: q in qwerty, ' (and ") in dvorak */
  CHECK(qx_json_string_is(at(keymap, "keys", "qwerty", "q"), "d+"));
  CHECK(qx_json_string_is(at(keymap, "keys", "dvorak", "'"), "d+"));
  CHECK(qx_json_string_is(at(keymap, "keys", "dvorak", "\""), "d+"));
  CHECK(at(keymap, "keys", "dvorak", "q") == NULL);
  /* the common keys in both; the "0" key first (JS lists it first) */
  CHECK(qx_json_string_is(at(keymap, "keys", "dvorak", "arrowleft"), "prev"));
  CHECK(qx_json_string_is(at(keymap, "keys", "qwerty", "0"), "reset"));
  CHECK(strcmp(at(keymap, "keys", "qwerty", NULL)->first->key, "0") == 0);
  CHECK(at(keymap, "keys", "qwerty", NULL)->count == 28);
  CHECK(at(keymap, "keys", "qwerty", "ctrl") == NULL);
  CHECK(qx_json_string_is(at(keymap, "ctrl", "dvorak", "Z"), "redo-edit"));

  /* hints: arrows and Enter by name, Ctrl's spelled out */
  CHECK(
    qx_json_string_is(at(keymap, "hint", "qwerty", "prev"), "\xe2\x86\x90"));
  CHECK(qx_json_string_is(at(keymap, "hint", "qwerty", "confirm"), "Enter"));
  CHECK(qx_json_string_is(at(keymap, "hint", "dvorak", "c+"), ","));
  CHECK(qx_json_string_is(at(keymap, "hint", "qwerty", "keys"), "?"));
  CHECK(qx_json_string_is(at(keymap, "hint", "qwerty", "redo-edit"),
                          "Ctrl+Shift+Z"));

  /* the dialog: actions in its order, a key's every spelling */
  char* rows = qx_json_to_text(at(keymap, "rows", "dvorak", NULL));
  static const char DVORAK_FIRST[] =
    "[[[\",\",\"<\"],\"C +\"],[[\"O\"],\"C \xe2\x88\x92\"],";
  CHECK(strncmp(rows, DVORAK_FIRST, sizeof DVORAK_FIRST - 1) == 0);
  CHECK(strstr(rows, "[[\"Arrowleft\"],\"previous frame\"]") != NULL);
  CHECK(strstr(rows, "[[\"?\",\"/\"],\"this keymap\"]") != NULL);
  CHECK(strstr(rows, "[[\"Ctrl+Z\"],\"undo last edit\"]") != NULL);
  CHECK(strstr(rows, "[[\"0\"],\"reset C/M/Y/D\"]") != NULL);
  free(rows);
  CHECK(at(keymap, "rows", "qwerty", NULL)->count == 29);
  qx_json_free(keymap);
  free(text);
}

int main(void) {
  test_presets();
  return TEST_DONE();
}
