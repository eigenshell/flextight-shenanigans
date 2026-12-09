/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_scan_file.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_engine.h"
#include "qx_cli_library.h"

typedef struct change_call {
  const qx_json* frames;
  qx_write_function* write_change;
  const void* context;
} change_call;

static int32_t keep_parsed(qx_cli_scan_file* file, ftw* engine,
                           const char* library_folder, const char* scan_id,
                           const char* scan_json, ft_err* error) {
  memset(file, 0, sizeof *file);
  file->engine = engine;
  file->library_folder = library_folder;
  if(strlen(scan_id) >= sizeof file->scan_id) {
    return ft_fail(error, "scan %s: the name is too long", scan_id);
  }
  snprintf(file->scan_id, sizeof file->scan_id, "%s", scan_id);
  file->scan = qx_json_parse(scan_json, strlen(scan_json), error);
  if(qx_json_is_object(file->scan) == false) {
    qx_json_free(file->scan);
    file->scan = NULL;
    return ft_fail(error, "scan %s: scan.json is not an object", scan_id);
  }
  return 0;
}

int32_t qx_cli_scan_file_take(qx_cli_scan_file* file, ftw* engine,
                              const char* library_folder, const char* scan_id,
                              const char* scan_json, ft_err* error) {
  return keep_parsed(file, engine, library_folder, scan_id, scan_json, error);
}

static int32_t check_state(qx_cli_scan_file* file, const char* text,
                           ft_err* error) {
  qx_json* state = qx_cli_engine_json_answer(
    file->engine, ftw_scan_state(file->engine, text, strlen(text)),
    "scan state", error);
  if(state == NULL) return -1;
  int32_t result = 0;
  if(qx_json_string_is(qx_json_get(state, "state"), "ok") == false) {
    const qx_json* name = qx_json_get(state, "state");
    const qx_json* why = qx_json_get(state, "why");
    result = ft_fail(
      error, "scan %s: %s: %s: not opened", file->scan_id,
      name != NULL && name->type == QX_JSON_STRING ? name->string : "broken",
      why != NULL && why->type == QX_JSON_STRING ? why->string : "");
  }
  qx_json_free(state);
  return result;
}

int32_t qx_cli_scan_file_read(qx_cli_scan_file* file, ftw* engine,
                              const char* library_folder, const char* scan_id,
                              ft_err* error) {
  memset(file, 0, sizeof *file);
  file->engine = engine;
  snprintf(file->scan_id, sizeof file->scan_id, "%s", scan_id);
  char* text = qx_cli_library_read_scan(library_folder, scan_id, error);
  if(text == NULL) return -1;
  int32_t result = check_state(file, text, error);
  if(result == 0) {
    result = keep_parsed(file, engine, library_folder, scan_id, text, error);
  }
  free(text);
  return result;
}

static int32_t set_owned(qx_cli_scan_file* file, const char* key,
                         qx_json* value, ft_err* error) {
  if(value == NULL || qx_json_set(file->scan, key, value) != 0) {
    return ft_fail(error, "out of memory");
  }
  return 0;
}

static int32_t write_string(const void* context, ft_text_buffer* buffer,
                            ft_err* error) {
  (void)error;
  qx_json_write_string(context, buffer);
  return 0;
}

int32_t qx_cli_scan_file_set_text(qx_cli_scan_file* file, const char* key,
                                  const char* text, ft_err* error) {
  char* quoted = qx_write_into_new_text(write_string, text, error);
  if(quoted == NULL) return -1;
  qx_json* value = qx_json_parse(quoted, strlen(quoted), error);
  free(quoted);
  return set_owned(file, key, value, error);
}

int32_t qx_cli_scan_file_set_json(qx_cli_scan_file* file, const char* key,
                                  const qx_json* value, ft_err* error) {
  return set_owned(file, key, qx_json_new_copy(value), error);
}

const char* qx_cli_scan_file_text_or_empty(const qx_cli_scan_file* file,
                                           const char* key) {
  const qx_json* value = qx_json_get(file->scan, key);
  return value != NULL && value->type == QX_JSON_STRING ? value->string : "";
}

char* qx_cli_scan_file_text(const qx_cli_scan_file* file) {
  return qx_json_to_text(file->scan);
}

int32_t qx_cli_scan_file_save(qx_cli_scan_file* file, ft_err* error) {
  char* text = qx_cli_scan_file_text(file);
  if(text == NULL) return ft_fail(error, "out of memory");
  int32_t result = 0;
  if(ftw_scan_check(file->engine, text, strlen(text)) != 0) {
    result =
      ft_fail(error, "scan %s: %s", file->scan_id, ftw_error(file->engine));
  } else if(ftw_out_len(file->engine) > 0) {
    result = ft_fail(error, "scan %s: not written: %.*s", file->scan_id,
                     (int)ftw_out_len(file->engine),
                     (const char*)ftw_out(file->engine));
  } else {
    result = qx_cli_library_write_scan(file->library_folder, file->scan_id,
                                       text, error);
  }
  free(text);
  return result;
}

static bool is_in_a_folder_a_gone_file_may_leave(const char* path) {
  static const char* const FOLDERS[] = {"raw/", "out/", "out/thumbs/"};
  for(size_t index = 0; index < sizeof FOLDERS / sizeof FOLDERS[0]; index++) {
    size_t length = strlen(FOLDERS[index]);
    if(strncmp(path, FOLDERS[index], length) == 0 &&
       strchr(path + length, '/') == NULL &&
       path[length] != '\0') {
      return true;
    }
  }
  return false;
}

static void remove_gone_files(const qx_cli_scan_file* file,
                              const qx_json* gone) {
  for(const qx_json* path = gone != NULL ? gone->first : NULL; path != NULL;
      path = path->next) {
    if(path->type != QX_JSON_STRING ||
       is_in_a_folder_a_gone_file_may_leave(path->string) == false) {
      continue;
    }
    char full[QX_CLI_LIBRARY_PATH_BYTES];
    ft_err ignored = {""};
    if(qx_cli_library_scan_file_path(file->library_folder, file->scan_id,
                                     path->string, full, &ignored) == 0) {
      remove(full);
    }
  }
}

static int32_t take_film(qx_cli_scan_file* file, const qx_json* changed,
                         ft_err* error) {
  if(qx_json_is_js_truthy(qx_json_get(changed, "film")) == false) return 0;
  static const char* const KEYS[] = {"emulsion", "paper"};
  for(size_t index = 0; index < sizeof KEYS / sizeof KEYS[0]; index++) {
    const qx_json* value = qx_json_get(changed, KEYS[index]);
    if(value == NULL) {
      qx_json_remove(file->scan, KEYS[index]);
    } else if(qx_cli_scan_file_set_json(file, KEYS[index], value, error) != 0) {
      return -1;
    }
  }
  return 0;
}

int32_t qx_cli_scan_file_change(qx_cli_scan_file* file,
                                qx_write_function* write_change,
                                const void* context, ft_err* error) {
  char* frames = qx_json_to_text(qx_json_get(file->scan, "frames"));
  char* change = qx_write_into_new_text(write_change, context, error);
  if(frames == NULL || change == NULL) {
    free(frames);
    free(change);
    return ft_fail(error, "out of memory");
  }
  int status = ftw_scan_change(file->engine, frames, strlen(frames), change,
                               strlen(change));
  free(frames);
  free(change);
  qx_json* changed =
    qx_cli_engine_json_answer(file->engine, status, "scan record", error);
  if(changed == NULL) return -1;
  int32_t result = qx_cli_scan_file_set_json(
    file, "frames", qx_json_get(changed, "frames"), error);
  if(result == 0) result = take_film(file, changed, error);
  if(result == 0) result = qx_cli_scan_file_save(file, error);
  if(result == 0) remove_gone_files(file, qx_json_get(changed, "gone"));
  qx_json_free(changed);
  return result;
}

static int32_t write_scan_as_facts(const void* context, ft_text_buffer* buffer,
                                   ft_err* error) {
  (void)error;
  const qx_cli_scan_file* file = context;
  ft_append_text(buffer, "{\"scan\":");
  qx_json_write(file->scan, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

qx_json* qx_cli_scan_file_facts(qx_cli_scan_file* file, ft_err* error) {
  return qx_cli_engine_rule(file->engine, "facts", write_scan_as_facts, file,
                            error);
}

qx_json* qx_cli_scan_file_decode(qx_cli_scan_file* file, ft_err* error) {
  char* frames = qx_json_to_text(qx_json_get(file->scan, "frames"));
  if(frames == NULL) {
    ft_fail(error, "out of memory");
    return NULL;
  }
  int status = ftw_scan_decode(file->engine, frames, strlen(frames));
  free(frames);
  return qx_cli_engine_json_answer(file->engine, status, "scan record", error);
}

void qx_cli_scan_file_free(qx_cli_scan_file* file) {
  qx_json_free(file->scan);
  file->scan = NULL;
}
