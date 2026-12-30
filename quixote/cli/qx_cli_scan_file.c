/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_scan_file.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_engine.h"

typedef struct change_call {
  const qx_json* frames;
  qx_write_function* write_change;
  const void* context;
} change_call;

static void begin_file(qx_cli_scan_file* file, ftw* engine,
                       const char* library_folder, const qx_cli_place* place) {
  memset(file, 0, sizeof *file);
  file->engine = engine;
  file->library_folder = library_folder;
  file->place = *place;
}

int32_t qx_cli_scan_file_take(qx_cli_scan_file* file, ftw* engine,
                              const char* library_folder,
                              const qx_cli_place* place, const char* scan_json,
                              ft_err* error) {
  begin_file(file, engine, library_folder, place);
  file->scan = qx_json_parse(scan_json, strlen(scan_json), error);
  if(qx_json_is_object(file->scan) == false) {
    qx_json_free(file->scan);
    file->scan = NULL;
    return ft_fail(error, "scan %s: %s is not an object", place->id,
                   place->record);
  }
  return 0;
}

static int32_t check_state(const qx_cli_place* place, const qx_json* state,
                           ft_err* error) {
  if(qx_json_string_is(qx_json_get(state, "state"), "ok")) return 0;
  const qx_json* name = qx_json_get(state, "state");
  const qx_json* why = qx_json_get(state, "why");
  return ft_fail(
    error, "scan %s: %s: %s: not opened", place->id,
    name != NULL && name->type == QX_JSON_STRING ? name->string : "broken",
    why != NULL && why->type == QX_JSON_STRING ? why->string : "");
}

int32_t qx_cli_scan_file_read(qx_cli_scan_file* file, ftw* engine,
                              const char* library_folder,
                              const qx_cli_place* place, ft_err* error) {
  begin_file(file, engine, library_folder, place);
  qx_json* state =
    qx_cli_library_read_state(engine, library_folder, place, error);
  if(state == NULL) return -1;
  int32_t result = check_state(place, state, error);
  char* text = result == 0 ? qx_json_to_text(qx_json_get(state, "scan")) : NULL;
  qx_json_free(state);
  if(result != 0) return -1;
  if(text == NULL) return ft_fail(error, "out of memory");
  result =
    qx_cli_scan_file_take(file, engine, library_folder, place, text, error);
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
      ft_fail(error, "scan %s: %s", file->place.id, ftw_error(file->engine));
  } else if(ftw_out_len(file->engine) > 0) {
    result = ft_fail(error, "scan %s: not written: %.*s", file->place.id,
                     (int)ftw_out_len(file->engine),
                     (const char*)ftw_out(file->engine));
  } else {
    result = qx_cli_library_write_scan(file->library_folder, &file->place, text,
                                       error);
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
    if(qx_cli_library_scan_file_path(file->library_folder, &file->place,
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
