/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_json: JSON read into a tree, changed, and written back, as the
 * page's JSON.parse and JSON.stringify see it: what the page gives the
 * engine (scan.json, its records) is read here the way the browser would
 * read it. Browser tier: the heap and formatting into buffers, no files.
 *
 * Read as JSON.parse reads: numbers are doubles (1e400 is infinite, 1.0
 * is a whole number), strings UTF-8 (a lone \ud800 kept as its three
 * bytes, so it is written back as it came), and an object's key given
 * twice keeps its first place and its last value. */
#ifndef QX_JSON_H
#define QX_JSON_H

#include <stdbool.h>
#include <stddef.h>

#include "ft.h"
#include "ft_text.h"

/* what a value is */
typedef enum qx_json_type {
  QX_JSON_NULL,
  QX_JSON_BOOL,
  QX_JSON_NUMBER,
  QX_JSON_STRING,
  QX_JSON_ARRAY,
  QX_JSON_OBJECT
} qx_json_type;

/* One value; an array's or object's members hang below it, in order. */
typedef struct qx_json qx_json;
struct qx_json {
  /* what it is: says which fields below mean something */
  qx_json_type type;
  /* QX_JSON_BOOL: true or false */
  bool is_true;
  /* QX_JSON_NUMBER: its value */
  double number;
  /* QX_JSON_STRING: its UTF-8 bytes, NUL after them (a \u0000 inside
   * the string is a NUL too: use string_length) */
  char* string;
  /* QX_JSON_STRING: bytes in string, the NUL after them not counted */
  size_t string_length;
  /* a member of an object: its key (UTF-8, NUL after it); else NULL */
  char* key;
  /* bytes in key, the NUL after it not counted */
  size_t key_length;
  /* QX_JSON_ARRAY and QX_JSON_OBJECT: the first and last member */
  qx_json* first;
  qx_json* last;
  /* QX_JSON_ARRAY and QX_JSON_OBJECT: how many members */
  size_t count;
  /* the next member of the array or object this one is in; NULL last */
  qx_json* next;
};

/* Read text (length bytes, UTF-8) as one JSON value with nothing after it
 * but white space. Returns the tree (free it with qx_json_free), or NULL
 * with error saying what is wrong and at which byte ("unexpected 'x' at
 * byte 12"), or that memory ran out. */
qx_json* qx_json_parse(const char* text, size_t length, ft_err* error);

/* Free a tree from qx_json_parse or qx_json_new_*; NULL: nothing. A
 * member still in its object or array is freed with it, never alone. */
void qx_json_free(qx_json* value);

/* New values for qx_json_set (NULL when memory ran out). */
qx_json* qx_json_new_null(void);
qx_json* qx_json_new_bool(bool is_true);
qx_json* qx_json_new_number(double number);
/* a copy of value: the same type, number, string and members, keys too */
qx_json* qx_json_new_copy(const qx_json* value);

/* object's member named key (a NUL-terminated name), or NULL when it has
 * none or object is not an object. */
qx_json* qx_json_get(const qx_json* object, const char* key);

/* Whether value is an object (not an array, not null): the page's
 * isObject. */
bool qx_json_is_object(const qx_json* value);

/* object[key] = value, as JS assigns: an existing member keeps its place
 * and takes value (its old value freed), a new one goes last. object owns
 * value afterwards. Returns 0, or -1 when object is not an object or
 * memory ran out (value is freed then). */
int qx_json_set(qx_json* object, const char* key, qx_json* value);

/* delete object[key], as JS deletes: the member and its value freed;
 * nothing when there is none. */
void qx_json_remove(qx_json* object, const char* key);

/* Whether member's key is one JS's Object.keys lists first, an array
 * index ("0", "17", up to 2^32 - 2: no sign, no leading 0): its value in
 * *index. */
bool qx_json_is_index_key(const qx_json* member, double* index);

/* A whole number as JS's String(number) writes it, onto buffer: its
 * digits below 1e21, else the shortest text that reads back ("1e+21"). */
void qx_json_write_js_whole(double number, ft_text_buffer* buffer);

/* Whether a string value is the NUL-terminated text, byte for byte. */
bool qx_json_string_is(const qx_json* value, const char* text);

/* Write value as JSON.stringify(value) writes it (no white space) onto
 * buffer. Numbers are written with 17 digits, so JSON.parse reads back
 * the very same double (not always JSON.stringify's shortest text). */
void qx_json_write(const qx_json* value, ft_text_buffer* buffer);

/* value written as qx_json_write writes it, into a new text (malloc'd,
 * NUL-terminated: free it); NULL when memory ran out. */
char* qx_json_to_text(const qx_json* value);

/* text (NUL-terminated) as a JSON string: quoted and escaped as
 * qx_json_write escapes, onto buffer. */
void qx_json_write_string(const char* text, ft_text_buffer* buffer);

#endif
