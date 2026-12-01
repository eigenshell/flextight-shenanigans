/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_json: read as JSON.parse reads, written back so JSON.parse reads the
 * same values. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "test/ftest.h"

/* text (NUL-terminated) read; NULL on failure */
static qx_json* parse(const char* text) {
  return qx_json_parse(text, strlen(text), NULL);
}

/* text read and written back: the same as want */
static int round_trips_as(const char* text, const char* want) {
  qx_json* value = parse(text);
  if(value == NULL) return 0;
  char* written = qx_json_to_text(value);
  int same = written != NULL && strcmp(written, want) == 0;
  if(same == 0) fprintf(stderr, "wrote %s, want %s\n", written, want);
  free(written);
  qx_json_free(value);
  return same;
}

/* text refused, with a message starting with want */
static int refused_with(const char* text, const char* want) {
  ft_err error;
  qx_json* value = qx_json_parse(text, strlen(text), &error);
  if(value != NULL) {
    qx_json_free(value);
    return 0;
  }
  int same = strncmp(error.message, want, strlen(want)) == 0;
  if(same == 0) fprintf(stderr, "said %s, want %s\n", error.message, want);
  return same;
}

static void test_values(void) {
  qx_json* value =
    parse(" {\"a\": [1, -2.5, 1e3, true, false, null], \"b\": \"x\"} ");
  CHECK(value != NULL && value->type == QX_JSON_OBJECT && value->count == 2);
  const qx_json* a = qx_json_get(value, "a");
  CHECK(a->type == QX_JSON_ARRAY && a->count == 6);
  CHECK(a->first->number == 1 && a->first->next->number == -2.5);
  CHECK(a->first->next->next->number == 1000);
  CHECK(a->last->type == QX_JSON_NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "b"), "x"));
  CHECK(qx_json_get(value, "c") == NULL);
  CHECK(qx_json_is_object(value) && qx_json_is_object(a) == false);
  qx_json_free(value);
  /* past the double's range: infinite, as JSON.parse; written as null */
  value = parse("1e400");
  CHECK(value != NULL && isinf(value->number));
  qx_json_free(value);
  CHECK(round_trips_as("[1e400,-0,0.1,1730,1.0]",
                       "[null,-0,0.10000000000000001,1730,1]"));
}

static void test_strings(void) {
  /* the escapes, and characters beyond 0xFFFF from a surrogate pair */
  qx_json* value = parse("\"a\\\"b\\\\c\\/\\n\\u00e9\\ud83d\\ude00\"");
  CHECK(value != NULL && value->type == QX_JSON_STRING);
  CHECK(strcmp(value->string, "a\"b\\c/\n\xc3\xa9\xf0\x9f\x98\x80") == 0);
  qx_json_free(value);
  /* a NUL inside, counted */
  value = parse("\"a\\u0000b\"");
  CHECK(value != NULL && value->string_length == 3 && value->string[1] == 0);
  qx_json_free(value);
  /* written back: controls escaped, a lone surrogate as it came */
  CHECK(round_trips_as("\"\\u0001\\t\\ud800x\\u00e9\"",
                       "\"\\u0001\\t\\ud800x\xc3\xa9\""));
}

static void test_objects(void) {
  /* a key twice: its first place, its last value (JSON.parse) */
  CHECK(round_trips_as("{\"a\":1,\"b\":2,\"a\":3}", "{\"a\":3,\"b\":2}"));
  qx_json* value = parse("{\"a\":1,\"b\":{\"c\":[1,2]}}");
  CHECK(value != NULL);
  /* set: an old key keeps its place, a new one goes last */
  CHECK(qx_json_set(value, "a", qx_json_new_bool(true)) == 0);
  CHECK(qx_json_set(value, "z", qx_json_new_null()) == 0);
  /* a copy is its own */
  CHECK(qx_json_set(value, "d", qx_json_new_copy(qx_json_get(value, "b"))) ==
        0);
  qx_json_remove(value, "b");
  qx_json_remove(value, "nothing");
  char* text = qx_json_to_text(value);
  CHECK(text != NULL &&
        strcmp(text, "{\"a\":true,\"z\":null,\"d\":{\"c\":[1,2]}}") == 0);
  free(text);
  CHECK(value->count == 3);
  qx_json_remove(value, "d");
  CHECK(value->last == qx_json_get(value, "z"));
  /* set on what is not an object: refused, the value freed */
  CHECK(qx_json_set(qx_json_get(value, "a"), "x", qx_json_new_null()) == -1);
  qx_json_free(value);
}

static void test_refusals(void) {
  CHECK(refused_with("", "unexpected end of the text at byte 0"));
  CHECK(refused_with("{\"a\":1,}", "unexpected '}' at byte 7"));
  CHECK(refused_with("[1 2]", "unexpected '2' at byte 3"));
  CHECK(refused_with("01", "unexpected '1' at byte 1"));
  CHECK(refused_with("1.", "unexpected end of the text at byte 2"));
  CHECK(refused_with("\"a\nb\"", "unexpected byte 0x0a at byte 2"));
  CHECK(refused_with("\"\\x\"", "unexpected 'x' at byte 2"));
  CHECK(refused_with("\"\\u12\"", "unexpected"));
  CHECK(refused_with("tru", "unexpected 't' at byte 0"));
  CHECK(refused_with("{} x", "unexpected 'x' at byte 3"));
  CHECK(refused_with("{'a':1}", "unexpected ''' at byte 1"));
  /* deeper than the engine's stack allows */
  char deep[600];
  memset(deep, '[', sizeof deep - 1);
  deep[sizeof deep - 1] = '\0';
  CHECK(refused_with(deep, "nested deeper than 256"));
}

int main(void) {
  test_values();
  test_strings();
  test_objects();
  test_refusals();
  return TEST_DONE();
}
