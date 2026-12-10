/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_window.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"
#include "qx_plan.h"
#include "qx_text.h"

#define HASH_PART_BYTES_WITH_ITS_UNDERSCORE_H 10
#define RESCAN_PART_SHORTEST_BYTES 3

#define FOR_EACH_MEMBER(m, list)                                           \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_lowercase_hex(char c) {
  return is_digit(c) || (c >= 'a' && c <= 'f');
}

static uint32_t two_digit_number_at(const char* text) {
  return (uint32_t)(text[0] - '0') * 10 + (uint32_t)(text[1] - '0');
}

int32_t qx_window_frames_of_name(const char* name, size_t name_length,
                                 uint32_t frames[QX_WINDOW_FRAMES_MAX]) {
  if(name == NULL || name_length < 3 || name[0] != 'w')
    return QX_WINDOW_NOT_A_WINDOW_NAME;
  size_t at = 1;
  int32_t count = 0;
  for(;;) {
    bool is_pair =
      at + 2 <= name_length && is_digit(name[at]) && is_digit(name[at + 1]);
    if(is_pair == false || count == QX_WINDOW_FRAMES_MAX)
      return QX_WINDOW_NOT_A_WINDOW_NAME;
    frames[count++] = two_digit_number_at(name + at);
    at += 2;
    if(at >= name_length || name[at] != '.') break;
    at++;
  }
  if(at + HASH_PART_BYTES_WITH_ITS_UNDERSCORE_H > name_length ||
     name[at] != '_' ||
     name[at + 1] != 'h')
    return QX_WINDOW_NOT_A_WINDOW_NAME;
  for(size_t k = at + 2; k < at + HASH_PART_BYTES_WITH_ITS_UNDERSCORE_H; k++) {
    if(is_lowercase_hex(name[k]) == false) return QX_WINDOW_NOT_A_WINDOW_NAME;
  }
  at += HASH_PART_BYTES_WITH_ITS_UNDERSCORE_H;
  if(at == name_length) return count;
  if(at + RESCAN_PART_SHORTEST_BYTES > name_length ||
     name[at] != '_' ||
     name[at + 1] != 'g')
    return QX_WINDOW_NOT_A_WINDOW_NAME;
  for(at += 2; at < name_length; at++) {
    if(is_digit(name[at]) == false) return QX_WINDOW_NOT_A_WINDOW_NAME;
  }
  return count;
}

static bool is_string(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_STRING;
}

static double number_as_javascript_counts_it(const qx_json* value) {
  if(value == NULL) return NAN;
  if(value->type == QX_JSON_NUMBER) return value->number;
  if(value->type == QX_JSON_BOOL) return value->is_true ? 1 : 0;
  return value->type == QX_JSON_NULL ? 0 : NAN;
}

static double number_or_0_when_falsy(const qx_json* value) {
  return qx_json_is_js_truthy(value) ? number_as_javascript_counts_it(value)
                                     : 0;
}

static int32_t frames_of_name_member(const qx_json* facts,
                                     uint32_t frames[QX_WINDOW_FRAMES_MAX]) {
  const qx_json* name = qx_json_get(facts, "name");
  if(is_string(name) == false) return QX_WINDOW_NOT_A_WINDOW_NAME;
  return qx_window_frames_of_name(name->string, name->string_length, frames);
}

static void write_frames_or_null(const uint32_t* frames, int32_t count,
                                 ft_text_buffer* out) {
  if(count == QX_WINDOW_NOT_A_WINDOW_NAME) {
    ft_append_text(out, "null");
    return;
  }
  ft_append_text(out, "[");
  for(int32_t index = 0; index < count; index++) {
    ft_append_format(out, "%s%u", index > 0 ? "," : "",
                     (unsigned)frames[index]);
  }
  ft_append_text(out, "]");
}

static int32_t call_frames(const qx_json* in, ft_text_buffer* out) {
  uint32_t frames[QX_WINDOW_FRAMES_MAX];
  ft_append_text(out, "{\"frames\":");
  write_frames_or_null(frames, frames_of_name_member(in, frames), out);
  ft_append_text(out, "}");
  return 0;
}

static bool is_a_scan_still_to_come(const qx_json* task) {
  return qx_json_string_is(qx_json_get(task, "kind"), "scan") &&
         qx_json_string_is(qx_json_get(task, "srv"), "done") == false;
}

static void write_edge_check(const qx_json* task, ft_text_buffer* out) {
  const qx_json* bucket = qx_json_get(task, "bucket");
  const qx_json* body = qx_json_get(task, "body");
  const qx_json* along_um = qx_json_get(qx_json_get(body, "window"), "y");
  bool is_checked = is_a_scan_still_to_come(task) &&
                    qx_json_is_js_truthy(bucket) &&
                    qx_json_is_js_truthy(body) &&
                    along_um != NULL &&
                    along_um->type == QX_JSON_NUMBER;
  ft_append_text(out, ",\"edge\":");
  if(is_checked == false) {
    ft_append_text(out, "null");
    return;
  }
  ft_append_text(out, "{\"bucket\":");
  qx_json_write(bucket, out);
  ft_append_text(out, ",\"along_mm\":");
  qx_json_write_js_number(along_um->number / QX_WINDOW_UM_PER_MM, out);
  ft_append_text(out, "}");
}

static void write_number_or_null(const qx_json* value, ft_text_buffer* out) {
  if(value != NULL && value->type == QX_JSON_NUMBER) {
    qx_json_write(value, out);
  } else {
    ft_append_text(out, "null");
  }
}

static void write_probe_band_check(const qx_json* task, ft_text_buffer* out) {
  const qx_json* body = qx_json_get(task, "body");
  const qx_json* crop = qx_json_get(qx_json_get(body, "focus"), "crop");
  const qx_json* window = qx_json_get(body, "window");
  bool is_checked = is_a_scan_still_to_come(task) &&
                    qx_json_string_is(qx_json_get(task, "src"), "probe") &&
                    qx_json_is_js_truthy(body) &&
                    qx_json_is_js_truthy(crop);
  ft_append_text(out, ",\"probe_band\":");
  if(is_checked == false) {
    ft_append_text(out, "null");
    return;
  }
  const qx_json* numbers[] = {
    qx_json_get(window, "ppi"), qx_json_get(window, "bin"),
    qx_json_get(window, "x"),   qx_json_get(window, "y"),
    qx_json_get(crop, "x"),     qx_json_get(crop, "y"),
    qx_json_get(crop, "w"),     qx_json_get(crop, "h")};
  ft_append_text(out, "[");
  for(size_t index = 0; index < sizeof numbers / sizeof *numbers; index++) {
    if(index > 0) ft_append_text(out, ",");
    write_number_or_null(numbers[index], out);
  }
  ft_append_text(out, "]");
}

static int32_t call_follow(const qx_json* in, ft_text_buffer* out) {
  const qx_json* task = qx_json_get(in, "task");
  uint32_t frames[QX_WINDOW_FRAMES_MAX] = {0};
  int32_t count = frames_of_name_member(task, frames);
  bool is_window = count != QX_WINDOW_NOT_A_WINDOW_NAME;
  ft_append_text(out, "{\"frames\":");
  write_frames_or_null(frames, count, out);
  if(is_window) {
    write_edge_check(task, out);
    write_probe_band_check(task, out);
  } else {
    ft_append_text(out, ",\"edge\":null,\"probe_band\":null");
  }
  ft_append_text(out, "}");
  return 0;
}

static int32_t call_band(const qx_json* in, ft_text_buffer* out) {
  const qx_json* band = qx_json_get(in, "band");
  double px = number_or_0_when_falsy(qx_json_get(in, "px"));
  double bytes = number_or_0_when_falsy(qx_json_get(in, "bytes"));
  double lines = px != 0 ? bytes / (px * QX_WINDOW_RAW_BYTES_PER_PIXEL) : 0;
  double x0 = number_as_javascript_counts_it(qx_json_get(band, "x0"));
  double nx = number_as_javascript_counts_it(qx_json_get(band, "nx"));
  bool is_band_past_the_window =
    qx_json_is_js_truthy(band) == false ||
    lines < QX_WINDOW_BAND_LINES_TOO_FEW_TO_SCORE ||
    x0 >= px;
  ft_append_text(out, "{\"region\":");
  if(is_band_past_the_window || isnan(x0) || isnan(nx)) {
    ft_append_text(out, "null}");
    return 0;
  }
  ft_append_text(out, "{\"x0\":");
  qx_json_write_js_number(x0, out);
  ft_append_text(out, ",\"nx\":");
  qx_json_write_js_number(nx < px - x0 ? nx : px - x0, out);
  ft_append_text(out, "}}");
  return 0;
}

static bool are_the_same_frames(const qx_json* list, const uint32_t* frames,
                                int32_t count) {
  if(list == NULL ||
     list->type != QX_JSON_ARRAY ||
     list->count != (size_t)count)
    return false;
  int32_t index = 0;
  FOR_EACH_MEMBER(frame, list) {
    if(frame->type != QX_JSON_NUMBER || frame->number != frames[index])
      return false;
    index++;
  }
  return true;
}

static int32_t call_planned(const qx_json* in, ft_text_buffer* out,
                            ft_err* error) {
  const qx_json* name = qx_json_get(in, "name");
  uint32_t frames[QX_WINDOW_FRAMES_MAX];
  int32_t count = frames_of_name_member(in, frames);
  if(count == QX_WINDOW_NOT_A_WINDOW_NAME)
    return ft_fail(error, "window: a name that is no window's");
  FOR_EACH_MEMBER(planned, qx_json_get(in, "tasks")) {
    const qx_json* task = qx_json_get(planned, "task");
    if(are_the_same_frames(qx_json_get(task, "frames"), frames, count) == false)
      continue;
    const qx_json* planned_name = qx_json_get(planned, "name");
    bool is_same_name =
      is_string(planned_name) &&
      planned_name->string_length == name->string_length &&
      memcmp(planned_name->string, name->string, name->string_length) == 0;
    ft_append_text(out, "{\"planned\":");
    qx_json_write(planned, out);
    ft_append_format(out, ",\"same_name\":%s}",
                     is_same_name ? "true" : "false");
    return 0;
  }
  ft_append_text(out, "{\"planned\":null,\"same_name\":false}");
  return 0;
}

int32_t qx_window_read_found_peak(const char* task_json, size_t task_json_bytes,
                                  int32_t date_yyyymmdd,
                                  qx_focus_peak_result* peak,
                                  ft_err* error_or_null) {
  qx_json* task = qx_json_parse(task_json, task_json_bytes, error_or_null);
  if(task == NULL) return -1;
  const qx_json* found = qx_json_get(task, "found");
  int32_t status = 0;
  if(qx_json_is_object(found) == false) {
    status = ft_fail(error_or_null, "focus map: the probe found no peak");
  } else {
    double offset = number_as_javascript_counts_it(qx_json_get(found, "peak"));
    double scanned_at =
      number_as_javascript_counts_it(qx_json_get(task, "scan"));
    *peak = (qx_focus_peak_result){
      qx_plan_js_to_int32(
        number_as_javascript_counts_it(qx_json_get(task, "bucket"))),
      offset,
      qx_plan_js_to_int32(
        number_as_javascript_counts_it(qx_json_get(found, "crops"))),
      fabs(offset - scanned_at),
      number_or_0_when_falsy(qx_json_get(found, "width")),
      number_or_0_when_falsy(qx_json_get(found, "top")),
      date_yyyymmdd};
  }
  qx_json_free(task);
  return status;
}

typedef enum call_kind {
  CALL_FRAMES,
  CALL_FOLLOW,
  CALL_BAND,
  CALL_PLANNED,
  CALL_COUNT
} call_kind;

static const char* const CALL_NAMES[CALL_COUNT] = {
  "frames",
  "follow",
  "band",
  "planned",
};

typedef struct window_call {
  call_kind kind;
  const qx_json* in;
} window_call;

static int32_t write_call(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  const window_call* call = context;
  switch(call->kind) {
    case CALL_FRAMES:
      return call_frames(call->in, out);
    case CALL_FOLLOW:
      return call_follow(call->in, out);
    case CALL_BAND:
      return call_band(call->in, out);
    case CALL_PLANNED:
      return call_planned(call->in, out, error);
    case CALL_COUNT:
      break;
  }
  return -1;
}

char* qx_window(const char* call_name, const char* facts_json,
                size_t facts_json_bytes, ft_err* error) {
  if(error != NULL) error->message[0] = 0;
  size_t kind = 0;
  while(kind < CALL_COUNT && strcmp(CALL_NAMES[kind], call_name) != 0) kind++;
  if(kind == CALL_COUNT) {
    ft_fail(error, "no window call %s", call_name);
    return NULL;
  }
  qx_json* in = qx_json_parse(facts_json, facts_json_bytes, error);
  if(in == NULL) return NULL;
  window_call run = {(call_kind)kind, in};
  char* said = qx_write_into_new_text(write_call, &run, error);
  if(said == NULL && error != NULL && error->message[0] == 0)
    ft_fail(error, "out of memory");
  qx_json_free(in);
  return said;
}
