/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_engine.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FIRST_YEAR_OF_STRUCT_TM 1900

char* qx_cli_engine_text_or_null(const ftw* engine) {
  size_t length = ftw_out_len(engine);
  char* text = malloc(length + 1);
  if(text == NULL) return NULL;
  memcpy(text, ftw_out(engine), length);
  text[length] = '\0';
  return text;
}

qx_json* qx_cli_engine_json_or_null(const ftw* engine) {
  return qx_json_parse((const char*)ftw_out(engine), ftw_out_len(engine), NULL);
}

qx_json* qx_cli_engine_json_answer(ftw* engine, int status, const char* what,
                                   ft_err* error) {
  if(status < 0) {
    ft_fail(error, "%s: %s", what, ftw_error(engine));
    return NULL;
  }
  qx_json* answer =
    qx_json_parse((const char*)ftw_out(engine), ftw_out_len(engine), error);
  if(answer == NULL) ft_fail(error, "%s: not JSON", what);
  return answer;
}

qx_json* qx_cli_engine_ask(ftw* engine, qx_cli_engine_call* call,
                           const char* name, qx_write_function* write,
                           const void* context, ft_err* error) {
  char* input = qx_write_into_new_text(write, context, error);
  if(input == NULL) return NULL;
  int status = call(engine, name, strlen(name), input, strlen(input));
  free(input);
  return qx_cli_engine_json_answer(engine, status, name, error);
}

qx_json* qx_cli_engine_rule(ftw* engine, const char* name,
                            qx_write_function* write, const void* context,
                            ft_err* error) {
  return qx_cli_engine_ask(engine, ftw_scan_rules, name, write, context, error);
}

qx_json* qx_cli_engine_writer(ftw* engine, const char* name,
                              qx_write_function* write, const void* context,
                              ft_err* error) {
  return qx_cli_engine_ask(engine, ftw_writer, name, write, context, error);
}

qx_json* qx_cli_engine_queue(ftw* engine, const char* name,
                             qx_write_function* write, const void* context,
                             ft_err* error) {
  return qx_cli_engine_ask(engine, ftw_queue, name, write, context, error);
}

qx_json* qx_cli_engine_library(ftw* engine, const char* name,
                               qx_write_function* write, const void* context,
                               ft_err* error) {
  return qx_cli_engine_ask(engine, ftw_library_rules, name, write, context,
                           error);
}

qx_json* qx_cli_engine_print_rule(ftw* engine, const char* name,
                                  qx_write_function* write, const void* context,
                                  ft_err* error) {
  return qx_cli_engine_ask(engine, ftw_print_rules, name, write, context,
                           error);
}

int32_t qx_cli_engine_library_size(ftw* engine, const char* key, uint32_t* size,
                                   ft_err* error) {
  qx_json* sizes = qx_cli_engine_library(engine, "sizes",
                                         qx_cli_engine_write_text, "{}", error);
  if(sizes == NULL) return -1;
  const qx_json* value = qx_json_get(sizes, key);
  bool is_size = value != NULL &&
                 value->type == QX_JSON_NUMBER &&
                 value->number >= 1 &&
                 value->number <= UINT32_MAX;
  if(is_size) *size = (uint32_t)value->number;
  qx_json_free(sizes);
  if(is_size == false) return ft_fail(error, "sizes: no %s", key);
  return 0;
}

int32_t qx_cli_engine_write_text(const void* text, ft_text_buffer* buffer,
                                 ft_err* error) {
  (void)error;
  ft_append_text(buffer, text);
  return 0;
}

static int32_t fill_missing_texts(qx_json* object, const char* const* keys,
                                  size_t key_count) {
  if(qx_json_is_object(object) == false) return 0;
  for(size_t index = 0; index < key_count; index++) {
    if(qx_json_get(object, keys[index]) != NULL) continue;
    static const char EMPTY_TEXT[] = "\"\"";
    qx_json* empty = qx_json_parse(EMPTY_TEXT, sizeof EMPTY_TEXT - 1, NULL);
    if(qx_json_set(object, keys[index], empty) != 0) return -1;
  }
  return 0;
}

int32_t qx_cli_engine_write_missing_texts_as_empty(const qx_json* value,
                                                   const char* const* keys,
                                                   size_t key_count,
                                                   ft_text_buffer* buffer,
                                                   ft_err* error) {
  qx_json* copy = value != NULL ? qx_json_new_copy(value) : NULL;
  if(value != NULL && copy == NULL) return ft_fail(error, "out of memory");
  int32_t result = fill_missing_texts(copy, keys, key_count);
  bool is_array = copy != NULL && copy->type == QX_JSON_ARRAY;
  for(qx_json* item = is_array ? copy->first : NULL;
      item != NULL && result == 0; item = item->next) {
    result = fill_missing_texts(item, keys, key_count);
  }
  if(result == 0) {
    if(copy != NULL) {
      qx_json_write(copy, buffer);
    } else {
      ft_append_text(buffer, "null");
    }
  }
  qx_json_free(copy);
  return result == 0 ? 0 : ft_fail(error, "out of memory");
}

void qx_cli_engine_local_clock(int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS]) {
  time_t now = time(NULL);
  struct tm local;
  localtime_r(&now, &local);
  clock[0] = local.tm_year + FIRST_YEAR_OF_STRUCT_TM;
  clock[1] = local.tm_mon + 1;
  clock[2] = local.tm_mday;
  clock[3] = local.tm_hour;
  clock[4] = local.tm_min;
  clock[5] = local.tm_sec;
}

int32_t qx_cli_engine_open_print(ftw* engine, const char* scan_json,
                                 ft_err* error) {
  qx_json* opened = qx_cli_engine_json_answer(
    engine, ftw_print_open(engine, scan_json, strlen(scan_json)), "print",
    error);
  if(opened == NULL) return -1;
  const qx_json* why = qx_json_get(opened, "why");
  if(why != NULL && why->type == QX_JSON_STRING && why->string_length > 0) {
    fprintf(stderr, "qx: print: %s\n", why->string);
  }
  qx_json_free(opened);
  return 0;
}
