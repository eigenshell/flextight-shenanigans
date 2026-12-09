/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_recipe.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "qx_cli_command.h"
#include "qx_cli_engine.h"
#include "qx_cli_library.h"
#include "qx_cli_viewer.h"
#include "qx_text.h"

#define PROXY_BYTES_MAX (256 * 1024 * 1024)
#define CMYD_CLICK_COUNT 4

typedef struct frame_question {
  const qx_json* read;
  int32_t frame;
  double size_bytes_or_negative;
  const qx_json* out_folder_names_or_null;
} frame_question;

static int32_t write_frame_question(const void* context, ft_text_buffer* out,
                                    ft_err* error) {
  (void)error;
  const frame_question* question = context;
  ft_append_text(out, "{\"read\":");
  qx_json_write(question->read, out);
  ft_append_format(out, ",\"n\":%d,\"size\":", (int)question->frame);
  if(question->size_bytes_or_negative < 0) {
    ft_append_text(out, "null");
  } else {
    qx_json_write_js_number(question->size_bytes_or_negative, out);
  }
  ft_append_text(out, ",\"names\":");
  if(question->out_folder_names_or_null != NULL) {
    qx_json_write(question->out_folder_names_or_null, out);
  } else {
    ft_append_text(out, "[]");
  }
  ft_append_text(out, "}");
  return 0;
}

static qx_json* ask_frame(const qx_cli_recipe_frame* opened,
                          double size_bytes_or_negative,
                          const qx_json* names_or_null, ft_err* error) {
  frame_question question = {opened->read, opened->frame,
                             size_bytes_or_negative, names_or_null};
  char* input = qx_write_into_new_text(write_frame_question, &question, error);
  if(input == NULL) return NULL;
  int status = ftw_library_view_frame(opened->engine, input, strlen(input));
  free(input);
  qx_json* answer =
    qx_cli_engine_json_answer(opened->engine, status, "library frame", error);
  const char* why = qx_cli_text_member_or_empty(answer, "why");
  if(answer != NULL && why[0] != '\0') {
    ft_fail(error, "%s", why);
    qx_json_free(answer);
    return NULL;
  }
  return answer;
}

static FILE* open_scan_file(const qx_cli_recipe_frame* opened,
                            const char* inside, uint64_t* bytes,
                            ft_err* error) {
  char path[QX_CLI_LIBRARY_PATH_BYTES];
  if(qx_cli_library_scan_file_path(opened->library_folder, opened->scan_id,
                                   inside, path, error) != 0) {
    return NULL;
  }
  FILE* file = fopen(path, "rb");
  struct stat seen;
  if(file == NULL || fstat(fileno(file), &seen) != 0) {
    ft_fail(error, "%s %s", inside,
            errno == ENOENT ? "is not in the scan's folder" : strerror(errno));
    if(file != NULL) fclose(file);
    return NULL;
  }
  *bytes = (uint64_t)seen.st_size;
  return file;
}

int32_t qx_cli_recipe_open(qx_cli_recipe_frame* opened, ftw* engine,
                           const char* library_folder, const char* scan_id,
                           int32_t frame,
                           const qx_json* out_folder_names_or_null,
                           ft_err* error) {
  memset(opened, 0, sizeof *opened);
  opened->engine = engine;
  opened->library_folder = library_folder;
  opened->scan_id = scan_id;
  opened->frame = frame;
  opened->read =
    qx_cli_viewer_read_scan(engine, library_folder, scan_id, error);
  if(opened->read == NULL) return -1;
  opened->scan = qx_json_get(opened->read, "scan");
  opened->check = ask_frame(opened, -1, out_folder_names_or_null, error);
  if(opened->check == NULL) return -1;
  opened->entry = qx_cli_viewer_frame_or_null(opened->scan, frame);
  opened->raw = open_scan_file(opened, qx_cli_recipe_checked(opened, "raw"),
                               &opened->raw_bytes, error);
  if(opened->raw == NULL) return -1;
  qx_json* sized = ask_frame(opened, (double)opened->raw_bytes, NULL, error);
  if(sized == NULL) return -1;
  qx_json_free(sized);
  return 0;
}

const char* qx_cli_recipe_checked(const qx_cli_recipe_frame* opened,
                                  const char* key) {
  return qx_cli_text_member_or_empty(opened->check, key);
}

static const char* text_or_null(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_STRING ? value->string : NULL;
}

static int32_t js_int32_of(const qx_json* value) {
  if(value == NULL ||
     value->type != QX_JSON_NUMBER ||
     isfinite(value->number) == false) {
    return 0;
  }
  return (int32_t)value->number;
}

void qx_cli_recipe_of_the_frame(const qx_json* scan, const qx_json* entry,
                                qx_cli_recipe* recipe) {
  memset(recipe, 0, sizeof *recipe);
  recipe->emulsion_or_null = text_or_null(qx_json_get(scan, "emulsion"));
  recipe->paper_or_null = text_or_null(qx_json_get(scan, "paper"));
  const qx_json* cmyd = qx_json_get(entry, "cmyd");
  const qx_json* click = cmyd != NULL ? cmyd->first : NULL;
  for(uint32_t index = 0; index < CMYD_CLICK_COUNT && click != NULL; index++) {
    recipe->cmyd_clicks[index] = js_int32_of(click);
    click = click->next;
  }
  recipe->clockwise_degrees = js_int32_of(qx_json_get(entry, "rotate"));
  const qx_json* detail = qx_json_get(entry, "detail");
  recipe->detail_or_null = qx_json_is_js_truthy(detail) ? detail : NULL;
  const qx_json* job = qx_json_get(scan, "job");
  if(qx_json_is_js_truthy(job) == false) job = qx_json_get(scan, "detected");
  recipe->job_or_null =
    qx_json_is_js_truthy(job) && job->type == QX_JSON_STRING ? job : NULL;
}

double qx_cli_recipe_number_or_nan(const qx_json* object, const char* key) {
  const qx_json* value = qx_json_get(object, key);
  return value != NULL && value->type == QX_JSON_NUMBER ? value->number : NAN;
}

static int32_t engine_step(ftw* target, int status, ft_err* error) {
  if(status < 0) return ft_fail(error, "%s", ftw_error(target));
  return 0;
}

int32_t qx_cli_recipe_set(ftw* target, int32_t frame,
                          const qx_cli_recipe* recipe, ft_err* error) {
  const int32_t* clicks = recipe->cmyd_clicks;
  int32_t result =
    engine_step(target, ftw_print_new(target, recipe->emulsion_or_null), error);
  if(result == 0) {
    result = engine_step(target, ftw_print_paper(target, recipe->paper_or_null),
                         error);
  }
  if(result == 0) {
    result = engine_step(target,
                         ftw_print_clicks(target, frame, clicks[0], clicks[1],
                                          clicks[2], clicks[3]),
                         error);
  }
  if(result == 0) {
    result = engine_step(
      target, ftw_print_rotate(target, frame, recipe->clockwise_degrees),
      error);
  }
  const qx_json* detail = recipe->detail_or_null;
  if(result == 0 && detail != NULL) {
    result =
      engine_step(target,
                  ftw_detail(target, frame,
                             qx_cli_recipe_number_or_nan(detail, "nr_sensor"),
                             qx_cli_recipe_number_or_nan(detail, "nr_chroma")),
                  error);
  }
  const qx_json* job = recipe->job_or_null;
  if(result == 0 && job != NULL) {
    result = engine_step(
      target, ftw_job_load(target, job->string, job->string_length), error);
  }
  return result;
}

int32_t qx_cli_recipe_load_proxy(const qx_cli_recipe_frame* opened, ftw* target,
                                 ft_err* error) {
  const char* proxy = qx_cli_recipe_checked(opened, "proxy");
  uint64_t bytes = 0;
  FILE* file = open_scan_file(opened, proxy, &bytes, error);
  if(file == NULL) return -1;
  uint8_t* proxy_bytes =
    bytes <= PROXY_BYTES_MAX ? malloc(bytes > 0 ? (size_t)bytes : 1) : NULL;
  bool is_read =
    proxy_bytes != NULL && fread(proxy_bytes, 1, (size_t)bytes, file) == bytes;
  fclose(file);
  int32_t result =
    is_read
      ? engine_step(target, ftw_proxy_load(target, proxy_bytes, (size_t)bytes),
                    error)
      : ft_fail(error, "%s: cannot be read whole", proxy);
  free(proxy_bytes);
  return result;
}

uint8_t* qx_cli_recipe_read_head(const qx_cli_recipe_frame* opened,
                                 size_t* head_bytes, ft_err* error) {
  size_t bytes = (size_t)ftw_dng_head_bytes();
  if(bytes > opened->raw_bytes) bytes = (size_t)opened->raw_bytes;
  uint8_t* head = malloc(bytes > 0 ? bytes : 1);
  if(head == NULL) {
    ft_fail(error, "out of memory");
    return NULL;
  }
  if(qx_cli_recipe_read_rows(opened, 0, head, bytes, error) != 0) {
    free(head);
    return NULL;
  }
  *head_bytes = bytes;
  return head;
}

int32_t qx_cli_recipe_read_rows(const qx_cli_recipe_frame* opened,
                                uint64_t at_bytes, uint8_t* rows,
                                size_t row_bytes, ft_err* error) {
  if(fseeko(opened->raw, (off_t)at_bytes, SEEK_SET) != 0 ||
     fread(rows, 1, row_bytes, opened->raw) != row_bytes) {
    return ft_fail(error, "%s ended before its last row",
                   qx_cli_recipe_checked(opened, "raw"));
  }
  return 0;
}

qx_json* qx_cli_recipe_fields(ftw* target, ft_err* error) {
  if(ftw_text_fields(target) < 0) {
    ft_fail(error, "%s", ftw_error(target));
    return NULL;
  }
  const char* fields_text = ftw_fields(target);
  return qx_json_parse(fields_text, strlen(fields_text), error);
}

void qx_cli_recipe_close(qx_cli_recipe_frame* opened) {
  if(opened->raw != NULL) fclose(opened->raw);
  qx_json_free(opened->check);
  qx_json_free(opened->read);
  memset(opened, 0, sizeof *opened);
}
