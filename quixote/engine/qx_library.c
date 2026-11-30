/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_library: the library folder's library.json (qx_library.h). */
#include "qx_library.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* a macro's value as a string literal: the second macro expands it
 * first (1, not QX_LIBRARY_SCHEMA) */
#define TEXT_OF(x) #x
#define VALUE_TEXT_OF(x) TEXT_OF(x)

/* {"state","why","schema"} written twice: counted, then into a text */
static char* state_text(const char* state, const char* why, double schema) {
  ft_text_buffer count = {NULL, 0, 0};
  char* text = NULL;
  for(int pass = 0; pass < 2; pass++) {
    ft_text_buffer fill = {text, count.length + 1, 0};
    ft_text_buffer* buffer = pass == 0 ? &count : &fill;
    ft_append_text(buffer, "{\"state\":");
    qx_json_write_string(state, buffer);
    ft_append_text(buffer, ",\"why\":");
    qx_json_write_string(why, buffer);
    ft_append_format(buffer, ",\"schema\":%.17g}", schema);
    if(pass == 0) {
      text = malloc(count.length + 1);
      if(text == NULL) return NULL;
    }
  }
  return text;
}

/* "library.json " + what, broken */
static char* broken(const char* what) {
  size_t length = strlen(what) + sizeof "library.json ";
  char* why = malloc(length);
  if(why == NULL) return NULL;
  ft_text_buffer buffer = {why, length, 0};
  ft_append_text(&buffer, "library.json ");
  ft_append_text(&buffer, what);
  char* state = state_text("broken", why, 0);
  free(why);
  return state;
}

/* the first key in Object.keys order that is neither format nor schema;
 * NULL when there is none */
static const qx_json* find_extra_key(const qx_json* object) {
  const qx_json* smallest = NULL;
  double smallest_index = 0;
  for(const qx_json* m = object->first; m != NULL; m = m->next) {
    double index = 0;
    if(qx_json_is_index_key(m, &index) &&
       (smallest == NULL || index < smallest_index)) {
      smallest = m;
      smallest_index = index;
    }
  }
  if(smallest != NULL) return smallest;
  for(const qx_json* m = object->first; m != NULL; m = m->next) {
    bool known = (m->key_length == 6 && memcmp(m->key, "format", 6) == 0) ||
                 (m->key_length == 6 && memcmp(m->key, "schema", 6) == 0);
    if(known == false) return m;
  }
  return NULL;
}

/* what library.json holds, the parsed object's verdict */
static char* judge(const qx_json* o) {
  if(qx_json_is_object(o) == false) return broken("is not a JSON object");
  if(qx_json_string_is(qx_json_get(o, "format"), QX_LIBRARY_FORMAT) == false)
    return broken("has no \"format\": \"" QX_LIBRARY_FORMAT "\"");
  /* v1 is the first schema: below it there is nothing to migrate from */
  const qx_json* schema = qx_json_get(o, "schema");
  bool is_whole = schema != NULL &&
                  schema->type == QX_JSON_NUMBER &&
                  isfinite(schema->number) &&
                  floor(schema->number) == schema->number;
  if(is_whole == false || schema->number < 1)
    return broken("has no schema (a whole number from 1)");
  if(schema->number > QX_LIBRARY_SCHEMA) {
    char why[160];
    ft_text_buffer buffer = {why, sizeof why, 0};
    ft_append_text(&buffer,
                   "made by a newer version of this page (library schema ");
    qx_json_write_js_whole(schema->number, &buffer);
    ft_append_format(&buffer, ", this page knows %d)", QX_LIBRARY_SCHEMA);
    return state_text("newer", why, schema->number);
  }
  const qx_json* extra = find_extra_key(o);
  if(extra != NULL) {
    /* the key as JSON.stringify quotes it */
    ft_text_buffer count = {NULL, 0, 0};
    ft_append_text(&count, "has an unknown key ");
    qx_json_write_string(extra->key, &count);
    char* what = malloc(count.length + 1);
    if(what == NULL) return NULL;
    ft_text_buffer fill = {what, count.length + 1, 0};
    ft_append_text(&fill, "has an unknown key ");
    qx_json_write_string(extra->key, &fill);
    char* state = broken(what);
    free(what);
    return state;
  }
  return state_text("library", "", schema->number);
}

char* qx_library_state(const char* text, size_t length) {
  ft_err error;
  qx_json* o = qx_json_parse(text, length, &error);
  if(o == NULL) {
    char what[sizeof error.message + 32];
    ft_text_buffer buffer = {what, sizeof what, 0};
    ft_append_format(&buffer, "is not JSON (%s)", error.message);
    return broken(what);
  }
  char* state = judge(o);
  qx_json_free(o);
  return state;
}

char* qx_library_new_text(void) {
  static const char TEXT[] =
    "{\n  \"format\": \"" QX_LIBRARY_FORMAT
    "\",\n  \"schema\": " VALUE_TEXT_OF(QX_LIBRARY_SCHEMA) "\n}\n";
  char* text = malloc(sizeof TEXT);
  if(text != NULL) memcpy(text, TEXT, sizeof TEXT);
  return text;
}
