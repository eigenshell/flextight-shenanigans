/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_library: what library.js finds in a folder's library.json (the
 * page test's states, tests/test_page.py), and the one it writes. */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_library.h"
#include "test/ftest.h"

/* text's state: state, why (the reason starts with it) and
 * schema */
static int state_is(const char* text, const char* state, const char* why,
                    double schema) {
  char* got = qx_library_state(text, strlen(text));
  qx_json* value = got ? qx_json_parse(got, strlen(got), NULL) : NULL;
  const qx_json* said = qx_json_get(value, "why");
  int same = value != NULL &&
             qx_json_string_is(qx_json_get(value, "state"), state) &&
             said != NULL &&
             strncmp(said->string, why, strlen(why)) == 0 &&
             qx_json_get(value, "schema")->number == schema;
  if(same == 0) fprintf(stderr, "said %s\n", got);
  qx_json_free(value);
  free(got);
  return same;
}

static void test_states(void) {
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": 1}",
                 "library", "", 1));
  CHECK(state_is("{\"schema\": 1.0, \"format\": \"flextight-library\"}",
                 "library", "", 1));
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": 2}", "newer",
                 "made by a newer version of this page (library schema 2, "
                 "this page knows 1)",
                 2));
  CHECK(state_is("{", "broken", "library.json is not JSON (", 0));
  CHECK(state_is("[]", "broken", "library.json is not a JSON object", 0));
  CHECK(state_is("{\"format\": \"other\", \"schema\": 1}", "broken",
                 "library.json has no \"format\": \"flextight-library\"", 0));
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 1, "
             "\"x\": 0}",
             "broken", "library.json has an unknown key \"x\"", 0));
  /* Object.keys order: an index key first */
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 1, "
             "\"x\": 0, \"7\": 0}",
             "broken", "library.json has an unknown key \"7\"", 0));
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": \"1\"}",
                 "broken", "library.json has no schema (a whole number from 1)",
                 0));
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": 0}", "broken",
                 "library.json has no schema (a whole number from 1)", 0));
  /* newer is said before an unknown key */
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 3, "
             "\"x\": 0}",
             "newer", "made by a newer version", 3));
}

static void test_new_text(void) {
  char* text = qx_library_new_text();
  /* pinned: the page test's marker (JSON.stringify(..., null, 2)) */
  CHECK(text != NULL &&
        strcmp(text,
               "{\n  \"format\": \"flextight-library\",\n  \"schema\": "
               "1\n}\n") == 0);
  CHECK(state_is(text, "library", "", QX_LIBRARY_SCHEMA));
  free(text);
}

int main(void) {
  test_states();
  test_new_text();
  return TEST_DONE();
}
