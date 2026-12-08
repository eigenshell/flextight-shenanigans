/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_library.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"

#define TOKENS_AS_STRING_LITERAL(x) #x
#define MACRO_VALUE_AS_STRING_LITERAL(x) TOKENS_AS_STRING_LITERAL(x)

#define FIRST_LIBRARY_SCHEMA 1
#define FIRST_LIBRARY_SCHEMA_WITH_A_PATH 2

typedef struct library_state {
  const char* state;
  const char* why;
  double schema;
  const char* path;
  size_t path_length;
} library_state;

static int32_t write_state(const void* context, ft_text_buffer* buffer,
                           ft_err* error) {
  (void)error;
  const library_state* library = context;
  ft_append_text(buffer, "{\"state\":");
  qx_json_write_string(library->state, buffer);
  ft_append_text(buffer, ",\"why\":");
  qx_json_write_string(library->why, buffer);
  ft_append_format(buffer, ",\"schema\":%.17g", library->schema);
  ft_append_text(buffer, ",\"path\":");
  qx_json_write_string_bytes(library->path, library->path_length, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

static char* state_text(const char* state, const char* why, double schema,
                        const char* path, size_t path_length) {
  library_state library = {state, why, schema, path, path_length};
  return qx_write_into_new_text(write_state, &library, NULL);
}

static int32_t write_unknown_key(const void* context, ft_text_buffer* buffer,
                                 ft_err* error) {
  (void)error;
  ft_append_text(buffer, "has an unknown key ");
  qx_json_write_string(context, buffer);
  return 0;
}

static char* broken_state_saying(const char* what) {
  size_t length = strlen(what) + sizeof "library.json ";
  char* why = malloc(length);
  if(why == NULL) return NULL;
  ft_text_buffer buffer = {why, length, 0};
  ft_append_text(&buffer, "library.json ");
  ft_append_text(&buffer, what);
  char* state = state_text("broken", why, 0, "", 0);
  free(why);
  return state;
}

static const qx_json* first_unknown_key_in_object_keys_order(
  const qx_json* object, double schema) {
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
                 (m->key_length == 6 && memcmp(m->key, "schema", 6) == 0) ||
                 (schema >= FIRST_LIBRARY_SCHEMA_WITH_A_PATH &&
                  m->key_length == 4 &&
                  memcmp(m->key, "path", 4) == 0);
    if(known == false) return m;
  }
  return NULL;
}

static char* state_of_library_object(const qx_json* o) {
  if(qx_json_is_object(o) == false)
    return broken_state_saying("is not a JSON object");
  if(qx_json_string_is(qx_json_get(o, "format"), QX_LIBRARY_FORMAT) == false)
    return broken_state_saying("has no \"format\": \"" QX_LIBRARY_FORMAT "\"");
  const qx_json* schema = qx_json_get(o, "schema");
  bool is_whole = schema != NULL &&
                  schema->type == QX_JSON_NUMBER &&
                  isfinite(schema->number) &&
                  floor(schema->number) == schema->number;
  if(is_whole == false || schema->number < FIRST_LIBRARY_SCHEMA)
    return broken_state_saying("has no schema (a whole number from 1)");
  if(schema->number > QX_LIBRARY_SCHEMA) {
    char why[160];
    ft_text_buffer buffer = {why, sizeof why, 0};
    ft_append_text(&buffer,
                   "made by a newer version of this page (library schema ");
    qx_json_write_js_whole(schema->number, &buffer);
    ft_append_format(&buffer, ", this page knows %d)", QX_LIBRARY_SCHEMA);
    return state_text("newer", why, schema->number, "", 0);
  }
  const qx_json* extra =
    first_unknown_key_in_object_keys_order(o, schema->number);
  if(extra != NULL) {
    char* what = qx_write_into_new_text(write_unknown_key, extra->key, NULL);
    if(what == NULL) return NULL;
    char* state = broken_state_saying(what);
    free(what);
    return state;
  }
  const qx_json* path = qx_json_get(o, "path");
  if(path != NULL && path->type != QX_JSON_STRING)
    return broken_state_saying("has a path that is not text");
  return state_text("library", "", schema->number,
                    path != NULL ? path->string : "",
                    path != NULL ? path->string_length : 0);
}

char* qx_library_state(const char* library_json, size_t length) {
  ft_err error;
  qx_json* o = qx_json_parse(library_json, length, &error);
  if(o == NULL) {
    char what[sizeof error.message + 32];
    ft_text_buffer buffer = {what, sizeof what, 0};
    ft_append_format(&buffer, "is not JSON (%s)", error.message);
    return broken_state_saying(what);
  }
  char* state = state_of_library_object(o);
  qx_json_free(o);
  return state;
}

char* qx_library_new_text(void) {
  static const char TEXT[] =
    "{\n  \"format\": \"" QX_LIBRARY_FORMAT
    "\",\n  \"schema\": " MACRO_VALUE_AS_STRING_LITERAL(
      QX_LIBRARY_SCHEMA) "\n}\n";
  char* text = malloc(sizeof TEXT);
  if(text != NULL) memcpy(text, TEXT, sizeof TEXT);
  return text;
}
