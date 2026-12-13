/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_JSON_H
#define QX_JSON_H

#include <stdbool.h>
#include <stddef.h>

#include "ft.h"
#include "ft_text.h"
#include "qx_text.h"

#define QX_JSON_JS_NUMBER_TEXT_BYTES 32

typedef enum qx_json_type {
  QX_JSON_NULL,
  QX_JSON_BOOL,
  QX_JSON_NUMBER,
  QX_JSON_STRING,
  QX_JSON_ARRAY,
  QX_JSON_OBJECT
} qx_json_type;

typedef struct qx_json qx_json;
struct qx_json {
  qx_json_type type;
  bool is_true;
  double number;
  char* string;
  size_t string_length;
  char* key;
  size_t key_length;
  qx_json* first;
  qx_json* last;
  size_t count;
  qx_json* next;
};

qx_json* qx_json_parse(const char* text, size_t length, ft_err* error);

void qx_json_free(qx_json* value_or_null);

qx_json* qx_json_new_null(void);
qx_json* qx_json_new_bool(bool is_true);
qx_json* qx_json_new_number(double number);
qx_json* qx_json_new_copy(const qx_json* value_or_null);

qx_json* qx_json_get(const qx_json* object, const char* key);

bool qx_json_is_object(const qx_json* value);

int qx_json_set(qx_json* object, const char* key, qx_json* owned_value);

void qx_json_remove(qx_json* object, const char* key);

int qx_json_rename_in_place(qx_json* object, const char* old_key,
                            const char* new_key);

bool qx_json_is_index_key(const qx_json* member, double* index);

void qx_json_write_js_whole(double whole_number, ft_text_buffer* buffer);

void qx_json_write_js_number(double number, ft_text_buffer* buffer);

void qx_json_write_number(double number, ft_text_buffer* buffer);

void qx_json_write_js_text(const qx_json* value_or_null_for_undefined,
                           ft_text_buffer* buffer);

bool qx_json_is_js_truthy(const qx_json* value_or_null_for_undefined);

bool qx_json_string_is(const qx_json* value, const char* text);

void qx_json_write(const qx_json* value, ft_text_buffer* buffer);

char* qx_json_to_text(const qx_json* value);

void qx_json_write_string(const char* text, ft_text_buffer* buffer);

void qx_json_write_string_bytes(const char* bytes, size_t length,
                                ft_text_buffer* buffer);

typedef struct qx_json_call {
  size_t kind;
  qx_json* in;
} qx_json_call;

char* qx_json_run_call(const char* const* call_names, size_t call_count,
                       const char* unknown_call_words, const char* call_name,
                       const char* json, size_t json_bytes,
                       qx_write_function* write_call, ft_err* error_or_null);

#endif
