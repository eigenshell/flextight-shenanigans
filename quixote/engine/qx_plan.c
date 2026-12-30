/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_plan.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_probe.h"
#include "ft_text.h"
#include "qx_json.h"
#include "qx_text.h"
#include "qx_window.h"

#define UM_PER_INCH 25400
#define COLOUR_ROW_ALIGNMENT_DROPPED_LINES 12
#define MOST_FILE_BASES_PER_FRAME 999

int32_t qx_plan_js_to_int32(double number) {
  if(!isfinite(number)) return 0;
  double whole = fmod(trunc(number), 4294967296.0);
  if(whole < 0) whole += 4294967296.0;
  if(whole >= 2147483648.0) whole -= 4294967296.0;
  return (int32_t)whole;
}

double qx_plan_js_math_round(double number) {
  double below = floor(number);
  double rounded = number - below >= 0.5 ? below + 1 : below;
  return rounded == 0 ? copysign(0.0, number) : rounded;
}

static double number_as_passed_to_wasm(const qx_json* value) {
  if(value == NULL) return NAN;
  if(value->type == QX_JSON_NUMBER) return value->number;
  if(value->type == QX_JSON_BOOL) return value->is_true ? 1 : 0;
  return value->type == QX_JSON_NULL ? 0 : NAN;
}

static void write_as_js_text(const qx_json* value, ft_text_buffer* buffer,
                             bool is_inside_join) {
  if(value == NULL || value->type == QX_JSON_NULL) {
    if(is_inside_join == false)
      ft_append_text(buffer, value ? "null" : "undefined");
    return;
  }
  switch(value->type) {
    case QX_JSON_BOOL:
      ft_append_text(buffer, value->is_true ? "true" : "false");
      break;
    case QX_JSON_NUMBER:
      qx_json_write_js_number(value->number, buffer);
      break;
    case QX_JSON_STRING:
      ft_append_text(buffer, value->string);
      break;
    case QX_JSON_ARRAY:
      for(const qx_json* m = value->first; m != NULL; m = m->next) {
        if(m != value->first) ft_append_text(buffer, ",");
        write_as_js_text(m, buffer, true);
      }
      break;
    case QX_JSON_NULL:
    case QX_JSON_OBJECT:
      ft_append_text(buffer, "[object Object]");
      break;
  }
}

static void write_frames_said(const qx_json* frames, ft_text_buffer* buffer) {
  ft_append_text(buffer,
                 frames != NULL && frames->count > 1 ? "frames " : "frame ");
  for(const qx_json* m = frames != NULL ? frames->first : NULL; m != NULL;
      m = m->next) {
    if(m != frames->first) ft_append_text(buffer, ", ");
    write_as_js_text(m, buffer, true);
  }
}

static void write_key(const char* key, bool is_first_member,
                      ft_text_buffer* buffer) {
  if(is_first_member == false) ft_append_text(buffer, ",");
  qx_json_write_string(key, buffer);
  ft_append_text(buffer, ":");
}

static void write_number_member(const char* key, double number,
                                ft_text_buffer* buffer) {
  write_key(key, false, buffer);
  qx_json_write_number(number, buffer);
}

static void write_json_or_null(const qx_json* value_or_null,
                               ft_text_buffer* buffer) {
  if(value_or_null == NULL) {
    ft_append_text(buffer, "null");
  } else {
    qx_json_write(value_or_null, buffer);
  }
}

static void write_member_unless_undefined(const char* key, const qx_json* value,
                                          ft_text_buffer* buffer) {
  if(value == NULL) return;
  write_key(key, false, buffer);
  qx_json_write(value, buffer);
}

static bool array_holds_string(const qx_json* list, const char* text,
                               size_t length) {
  if(list == NULL || list->type != QX_JSON_ARRAY) return false;
  for(const qx_json* m = list->first; m != NULL; m = m->next) {
    if(m->type == QX_JSON_STRING &&
       m->string_length == length &&
       memcmp(m->string, text, length) == 0)
      return true;
  }
  return false;
}

static qx_json* member_named_by_number(const qx_json* object, double number) {
  char key[32];
  ft_text_buffer buffer = {key, sizeof key, 0};
  qx_json_write_js_number(number, &buffer);
  return qx_json_get(object, key);
}

static qx_json* parse(const char* text, size_t length, ft_err* error) {
  if(text == NULL) {
    ft_fail(error, "plan: no JSON");
    return NULL;
  }
  return qx_json_parse(text, length, error);
}

int qx_plan_sizes_read(const char* text, size_t length,
                       const int32_t* job_frame_numbers, size_t job_frame_count,
                       qx_plan_sizes* sizes, ft_err* error) {
  *sizes = (qx_plan_sizes){NULL, NULL, NULL, 0, false};
  qx_json* spec = parse(text, length, error);
  if(spec == NULL) return -1;
  size_t slots = job_frame_count ? job_frame_count : 1;
  sizes->target_long_side_px_or_0_unplanned =
    malloc(slots * sizeof *sizes->target_long_side_px_or_0_unplanned);
  sizes->focus_probe_before_window =
    malloc(slots * sizeof *sizes->focus_probe_before_window);
  sizes->speed_over_dmax = malloc(slots * sizeof *sizes->speed_over_dmax);
  if(sizes->target_long_side_px_or_0_unplanned == NULL ||
     sizes->focus_probe_before_window == NULL ||
     sizes->speed_over_dmax == NULL) {
    qx_json_free(spec);
    qx_plan_sizes_free(sizes);
    return ft_fail(error, "out of memory");
  }
  const qx_json* planned = qx_json_get(spec, "planned");
  const qx_json* pairs = qx_json_get(spec, "px");
  bool is_any = false;
  for(size_t index = 0; index < job_frame_count; index++) {
    double n = job_frame_numbers[index];
    double px = 0;
    bool is_planned = false;
    for(const qx_json* p = planned ? planned->first : NULL; p; p = p->next)
      is_planned = is_planned || number_as_passed_to_wasm(p) == n;
    if(qx_json_string_is(
         member_named_by_number(qx_json_get(spec, "decision"), n), "skipped"))
      is_planned = false;
    const qx_json* ppi = member_named_by_number(qx_json_get(spec, "ppi"), n);
    if(qx_json_is_js_truthy(ppi) == false) ppi = qx_json_get(spec, "scan_ppi");
    for(const qx_json* p = pairs ? pairs->first : NULL; p && is_planned;
        p = p->next) {
      const qx_json* key = p->first;
      bool is_same = key != NULL &&
                     ppi != NULL &&
                     key->type == QX_JSON_NUMBER &&
                     ppi->type == QX_JSON_NUMBER &&
                     key->number == ppi->number;
      if(is_same && qx_json_is_js_truthy(key->next))
        px = number_as_passed_to_wasm(key->next);
      if(is_same) break;
    }
    const qx_json* probe =
      member_named_by_number(qx_json_get(spec, "focus_probe"), n);
    if(probe == NULL || probe->type == QX_JSON_NULL)
      probe = qx_json_get(spec, "focus_probe_on");
    sizes->target_long_side_px_or_0_unplanned[sizes->count] = px;
    sizes->focus_probe_before_window[sizes->count] =
      qx_plan_js_to_int32(number_as_passed_to_wasm(probe));
    sizes->speed_over_dmax[sizes->count] = qx_json_is_js_truthy(
      member_named_by_number(qx_json_get(spec, "fastest"), n));
    if(ppi != NULL && ppi->type == QX_JSON_NUMBER && ppi->number == 1220)
      sizes->speed_over_dmax[sizes->count] = true;
    sizes->count++;
    is_any = is_any || px > 0;
  }
  sizes->is_empty =
    qx_json_is_js_truthy(qx_json_get(spec, "some")) && is_any == false;
  qx_json_free(spec);
  return 0;
}

void qx_plan_sizes_free(qx_plan_sizes* sizes) {
  free(sizes->target_long_side_px_or_0_unplanned);
  free(sizes->focus_probe_before_window);
  free(sizes->speed_over_dmax);
  *sizes = (qx_plan_sizes){NULL, NULL, NULL, 0, false};
}

static int32_t write_dofs(const void* context, ft_text_buffer* buffer,
                          ft_err* error) {
  const qx_json* frames = context;
  bool first = true;
  ft_append_text(buffer, "{");
  for(const qx_json* f = frames ? frames->first : NULL; f; f = f->next) {
    const qx_json* dof = qx_json_get(f, "dof");
    if(qx_json_is_js_truthy(qx_json_get(f, "scan")) == false) continue;
    char key[32];
    ft_text_buffer key_buffer = {key, sizeof key, 0};
    write_as_js_text(qx_json_get(f, "n"), &key_buffer, false);
    if(key_buffer.length == 0)
      return ft_fail(error, "dofs: a scanned frame's n writes no key");
    write_key(key, first, buffer);
    write_json_or_null(dof, buffer);
    first = false;
  }
  ft_append_text(buffer, "}");
  return 0;
}

char* qx_plan_dofs(const char* job_json, size_t length, ft_err* error) {
  qx_json* job = parse(job_json, length, error);
  if(job == NULL) return NULL;
  char* text =
    qx_write_into_new_text(write_dofs, qx_json_get(job, "frames"), error);
  qx_json_free(job);
  return text;
}

static int first_frame_of_window_name_or_minus_one(const qx_json* name) {
  if(name == NULL || name->type != QX_JSON_STRING) return -1;
  uint32_t frames[QX_WINDOW_FRAMES_MAX];
  if(qx_window_frames_of_name(name->string, name->string_length, frames) ==
     QX_WINDOW_NOT_A_WINDOW_NAME)
    return -1;
  return (int)frames[0];
}

typedef struct task_parts {
  const qx_json* input;
  const qx_json* task_entry;
  const char* posted_name;
  const qx_json* frames;
  int first_frame;
} task_parts;

static void write_task_body_with_posted_name(const task_parts* p,
                                             ft_text_buffer* buffer) {
  const qx_json* task = qx_json_get(p->task_entry, "task");
  bool has_name = false;
  ft_append_text(buffer, "{");
  for(const qx_json* m = task ? task->first : NULL; m; m = m->next) {
    if(task->type != QX_JSON_OBJECT) break;
    write_key(m->key, m == task->first, buffer);
    if(strcmp(m->key, "name") == 0) {
      qx_json_write_string(p->posted_name, buffer);
      has_name = true;
    } else {
      qx_json_write(m, buffer);
    }
  }
  if(has_name == false) {
    write_key(
      "name",
      task == NULL || task->first == NULL || task->type != QX_JSON_OBJECT,
      buffer);
    qx_json_write_string(p->posted_name, buffer);
  }
  ft_append_text(buffer, "}");
}

typedef struct record_field {
  const char* record_key;
  const char* task_key_or_null_for_first_frames_dof;
  const char* json_if_falsy_or_null_to_copy_as_is;
} record_field;

static const record_field RECORD_FIELDS[] = {
  {"keys", "keys", NULL},
  {"src", "source", NULL},
  {"bucket", "bucket", NULL},
  {"scan", "scan", NULL},
  {"step", "step", NULL},
  {"width", "width", "0"},
  {"reference", "reference", "0"},
  {"lean", "lean", "1"},
  {"frame", "frame", "0"},
  {"band", "band", NULL},
  {"offset_from", "offset_from", NULL},
  {"lean_from", "lean_from", NULL},
  {"dof", NULL, "0"}};

static int32_t write_task(const void* context, ft_text_buffer* buffer,
                          ft_err* error) {
  (void)error;
  const task_parts* p = context;
  const qx_json* t = p->task_entry;
  const qx_json* window = qx_json_get(qx_json_get(t, "task"), "window");
  const qx_json* scan = qx_json_get(t, "scan");
  ft_append_text(buffer, "{\"record\":{\"kind\":\"scan\",\"op\":\"scan\"");
  write_key("name", false, buffer);
  qx_json_write_string(p->posted_name, buffer);
  ft_append_text(buffer, ",\"window\":true");
  ft_append_text(buffer, ",\"state\":\"queued\",\"srv\":\"queued\"");
  write_member_unless_undefined("frames", p->frames, buffer);
  write_key("body", false, buffer);
  write_task_body_with_posted_name(p, buffer);
  for(size_t k = 0; k < sizeof RECORD_FIELDS / sizeof *RECORD_FIELDS; k++) {
    const record_field* f = &RECORD_FIELDS[k];
    const qx_json* value =
      f->task_key_or_null_for_first_frames_dof
        ? qx_json_get(t, f->task_key_or_null_for_first_frames_dof)
        : member_named_by_number(qx_json_get(p->input, "dofs"), p->first_frame);
    if(f->json_if_falsy_or_null_to_copy_as_is == NULL) {
      write_member_unless_undefined(f->record_key, value, buffer);
    } else {
      write_key(f->record_key, false, buffer);
      if(qx_json_is_js_truthy(value)) {
        qx_json_write(value, buffer);
      } else {
        ft_append_text(buffer, f->json_if_falsy_or_null_to_copy_as_is);
      }
    }
  }
  write_member_unless_undefined("rescan", qx_json_get(p->input, "rescan"),
                                buffer);
  ft_append_text(buffer, ",\"sharp\":[],\"more\":[]},\"say\":");
  if(qx_json_is_js_truthy(qx_json_get(t, "skipped"))) {
    char said[256];
    ft_text_buffer say = {said, sizeof said, 0};
    write_frames_said(p->frames, &say);
    ft_append_text(&say, ": using focus map.");
    qx_json_write_string(said, buffer);
  } else {
    ft_append_text(buffer, "\"\"");
  }
  ft_append_text(buffer, ",\"focus\":");
  if(qx_json_string_is(qx_json_get(t, "source"), "offset")) {
    ft_append_text(buffer, "{\"offset\":");
    write_json_or_null(scan, buffer);
    write_number_member("scale",
                        number_as_passed_to_wasm(qx_json_get(window, "ppi")) *
                          number_as_passed_to_wasm(qx_json_get(window, "bin")),
                        buffer);
    ft_append_text(buffer, ",\"source\":\"offset\",\"ccd\":");
    write_json_or_null(qx_json_get(t, "ccd"), buffer);
    ft_append_text(buffer, ",\"lens\":");
    write_json_or_null(qx_json_get(t, "lens"), buffer);
    ft_append_text(buffer, ",\"expected\":");
    write_json_or_null(scan, buffer);
    ft_append_text(buffer,
                   ",\"peak\":null,\"top\":null,\"crops\":[],"
                   "\"check\":null}");
  } else {
    ft_append_text(buffer, "null");
  }
  const qx_json* asked = qx_json_get(p->input, "asked");
  char said[256];
  ft_text_buffer full = {said, sizeof said, 0};
  write_frames_said(asked, &full);
  bool is_many = asked != NULL && asked->count > 1;
  ft_append_text(&full, is_many ? " wait for the scanner to finish"
                                : " waits for the scanner to finish");
  ft_append_text(buffer, ",\"full\":");
  qx_json_write_string(said, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

static void write_first_free_rescan_name(const qx_json* name,
                                         const qx_json* wins, char* text,
                                         size_t size) {
  for(long g = 1;; g++) {
    ft_text_buffer buffer = {text, size, 0};
    ft_append_text(&buffer, name->string);
    ft_append_format(&buffer, "_g%ld", g);
    if(array_holds_string(wins, text, buffer.length) == false) return;
  }
}

static bool is_open_already(const qx_json* in, const qx_json* name) {
  return array_holds_string(qx_json_get(in, "open"), name->string,
                            name->string_length);
}

static bool is_done_and_not_asked_again(const qx_json* in,
                                        const qx_json* name) {
  return array_holds_string(qx_json_get(in, "wins"), name->string,
                            name->string_length) &&
         qx_json_is_js_truthy(qx_json_get(in, "rescan")) == false;
}

char* qx_plan_task(const char* text, size_t length, ft_err* error) {
  qx_json* in = parse(text, length, error);
  if(in == NULL) return NULL;
  task_parts p = {in, qx_json_get(in, "task"), NULL, NULL, 0};
  const qx_json* name = qx_json_get(p.task_entry, "name");
  const qx_json* wins = qx_json_get(in, "wins");
  char* out = NULL;
  char renamed[96];
  p.first_frame = first_frame_of_window_name_or_minus_one(name);
  p.frames = qx_json_get(qx_json_get(p.task_entry, "task"), "frames");
  if(p.first_frame < 0 || name->string_length > 64) {
    ft_fail(error, "plan: a task's name is no window's");
  } else if(p.frames == NULL || p.frames->type != QX_JSON_ARRAY) {
    ft_fail(error, "plan: a task without frames");
  } else if(is_open_already(in, name) ||
            is_done_and_not_asked_again(in, name)) {
    out = malloc(sizeof "null");
    if(out != NULL) memcpy(out, "null", sizeof "null");
    if(out == NULL) ft_fail(error, "out of memory");
  } else {
    p.posted_name = name->string;
    if(array_holds_string(wins, name->string, name->string_length)) {
      write_first_free_rescan_name(name, wins, renamed, sizeof renamed);
      p.posted_name = renamed;
    }
    out = qx_write_into_new_text(write_task, &p, error);
  }
  qx_json_free(in);
  return out;
}

static int32_t write_band(const void* context, ft_text_buffer* buffer,
                          ft_err* error) {
  (void)error;
  const double* band = context;
  ft_append_text(buffer, "{\"y0\":");
  qx_json_write_number(band[0], buffer);
  write_number_member("ny", band[1], buffer);
  write_number_member("x0", band[2], buffer);
  write_number_member("nx", band[3], buffer);
  ft_append_text(buffer, "}");
  return 0;
}

char* qx_plan_band(const double ppi_bin_window_xy_um_crop_xywh_um[8],
                   ft_err* error) {
  const double* numbers = ppi_bin_window_xy_um_crop_xywh_um;
  double ppi = numbers[0], bin = numbers[1];
  double per = ppi / UM_PER_INCH,
         margin = ceil(COLOUR_ROW_ALIGNMENT_DROPPED_LINES / bin) + 1;
  double y0 = floor((numbers[5] - numbers[3]) * per) - margin;
  double x0 = floor((numbers[4] - numbers[2]) * per);
  double band[4] = {y0 > 0 ? y0 : 0, ceil(numbers[7] * per) + 2 * margin,
                    x0 > 0 ? x0 : 0, floor(numbers[6] * per)};
  for(int k = 0; k < 4; k++) {
    if(!isfinite(band[k])) {
      ft_fail(error, "band: the window and its crop in um");
      return NULL;
    }
  }
  return qx_write_into_new_text(write_band, band, error);
}

int qx_plan_sharp_read(const char* text, size_t length, qx_plan_sharp* sharp,
                       ft_err* error) {
  *sharp = (qx_plan_sharp){NULL, NULL, 0};
  qx_json* list = parse(text, length, error);
  if(list == NULL) return -1;
  size_t count = list->type == QX_JSON_ARRAY ? list->count : 0;
  sharp->offsets = malloc((count ? count : 1) * sizeof *sharp->offsets);
  sharp->scores = malloc((count ? count : 1) * sizeof *sharp->scores);
  int rc = 0;
  if(list->type != QX_JSON_ARRAY) rc = ft_fail(error, "focus probe: no crops");
  if(rc == 0 && (sharp->offsets == NULL || sharp->scores == NULL))
    rc = ft_fail(error, "out of memory");
  for(const qx_json* m = list->first; m != NULL && rc == 0; m = m->next) {
    if(m->type != QX_JSON_ARRAY) {
      rc = ft_fail(error, "focus probe: a crop is no [offset, score]");
      break;
    }
    const qx_json* offset = m->first;
    const qx_json* score = offset ? offset->next : NULL;
    sharp->offsets[sharp->count] = number_as_passed_to_wasm(offset);
    sharp->scores[sharp->count] = score == NULL || score->type == QX_JSON_NULL
                                    ? NAN
                                    : number_as_passed_to_wasm(score);
    sharp->count++;
  }
  qx_json_free(list);
  if(rc != 0) qx_plan_sharp_free(sharp);
  return rc;
}

void qx_plan_sharp_free(qx_plan_sharp* sharp) {
  free(sharp->offsets);
  free(sharp->scores);
  *sharp = (qx_plan_sharp){NULL, NULL, 0};
}

static double number_named_or_nan(const qx_json* object, const char* key) {
  const qx_json* value = qx_json_get(object, key);
  return value != NULL && value->type == QX_JSON_NUMBER ? value->number : NAN;
}

static int32_t write_check(const void* context, ft_text_buffer* buffer,
                           ft_err* error) {
  (void)error;
  const double* check = context;
  ft_append_text(buffer, "{\"check\":");
  if(isfinite(*check)) {
    qx_json_write_number(*check, buffer);
  } else {
    ft_append_text(buffer, "null");
  }
  ft_append_text(buffer, "}");
  return 0;
}

char* qx_plan_probe_check(double band_score, const char* found_json,
                          size_t found_length, ft_err* error) {
  qx_json* found = parse(found_json, found_length, error);
  if(found == NULL) return NULL;
  double peak = number_named_or_nan(found, "peak");
  double scanned_at = qx_plan_js_math_round(peak);
  double at_scan =
    ft_get_probe_curve_score(peak, number_named_or_nan(found, "top"),
                             number_named_or_nan(found, "k"), scanned_at);
  double check = band_score > 0 && at_scan > 0 ? band_score / at_scan : NAN;
  qx_json_free(found);
  return qx_write_into_new_text(write_check, &check, error);
}

static const char* const FOUND_KEYS_BESIDE_PEAK[] = {"top", "width", "crops",
                                                     "k"};

typedef struct answer_parts {
  const qx_json* decide;
  const char* frames_said;
  const qx_plan_probe_asked* asked;
  bool is_single_pass;
} answer_parts;

static void write_optics_at(const answer_parts* p, double offset,
                            ft_text_buffer* buffer) {
  int64_t ccd, lens;
  if(ft_find_focused_optics_positions(p->asked->lens,
                                      p->asked->ppi * p->asked->bin,
                                      (int64_t)offset, &ccd, &lens) != 0) {
    ft_append_text(buffer, ",\"ccd\":null,\"lens\":null");
    return;
  }
  ft_append_format(buffer, ",\"ccd\":%lld,\"lens\":%lld", (long long)ccd,
                   (long long)lens);
}

static void write_last_focus_kept(const answer_parts* p, double half,
                                  ft_text_buffer* buffer, ft_text_buffer* say) {
  const qx_json* d = p->decide;
  double offset = qx_plan_js_math_round(p->asked->centre_steps);
  write_number_member("offset", offset, buffer);
  write_number_member("half", half, buffer);
  ft_append_text(buffer, ",\"focus_body\":{\"offset\":");
  qx_json_write_number(offset, buffer);
  ft_append_text(buffer, "},\"found\":null,\"focus\":{\"offset\":");
  qx_json_write_number(offset, buffer);
  write_number_member("scale", p->asked->ppi * p->asked->bin, buffer);
  ft_append_text(buffer, ",\"source\":\"offset\"");
  write_optics_at(p, offset, buffer);
  write_number_member("expected", offset, buffer);
  ft_append_format(
    buffer,
    ",\"peak\":null,\"top\":null,\"check\":null},\"act\":\"focus\","
    "\"calibration\":%d",
    qx_json_is_js_truthy(qx_json_get(d, "edge")) ? 1 : 0);
  ft_append_text(say, ": ");
  write_as_js_text(qx_json_get(d, "none"), say, false);
  ft_append_text(say, " Scanned at the last known focus.");
}

static int32_t write_answer(const void* context, ft_text_buffer* buffer,
                            ft_err* error) {
  (void)error;
  const answer_parts* p = context;
  const qx_json* d = p->decide;
  const qx_json* peak = qx_json_get(d, "peak");
  char said[256];
  ft_text_buffer say = {said, sizeof said, 0};
  ft_append_text(buffer, "{");
  for(const qx_json* m = d->first; m != NULL; m = m->next) {
    write_key(m->key, m == d->first, buffer);
    qx_json_write(m, buffer);
  }
  const qx_json* next = qx_json_get(d, "next");
  if(next != NULL && next->type != QX_JSON_NULL) {
    ft_append_text(buffer, ",\"focus_body\":{\"sweep\":[");
    qx_json_write(next, buffer);
    ft_append_text(buffer, "]},\"act\":\"sweep\",\"calibration\":null}");
    return 0;
  }
  ft_append_text(&say, p->frames_said);
  double depth_of_field_steps = p->asked->depth_of_field_steps;
  double half = depth_of_field_steps != 0 && !isnan(depth_of_field_steps)
                  ? qx_plan_js_math_round(depth_of_field_steps / 2)
                  : 0;
  if(peak != NULL && peak->type != QX_JSON_NULL) {
    double offset = qx_plan_js_math_round(number_as_passed_to_wasm(peak));
    ft_append_text(&say, ": focus found.");
    write_number_member("offset", offset, buffer);
    write_number_member("half", half, buffer);
    ft_append_text(buffer, ",\"focus_body\":{\"offset\":");
    qx_json_write_number(offset, buffer);
    ft_append_text(buffer, "},\"found\":{\"peak\":");
    qx_json_write(peak, buffer);
    for(size_t key = 0;
        key < sizeof FOUND_KEYS_BESIDE_PEAK / sizeof *FOUND_KEYS_BESIDE_PEAK;
        key++)
      write_member_unless_undefined(FOUND_KEYS_BESIDE_PEAK[key],
                                    qx_json_get(d, FOUND_KEYS_BESIDE_PEAK[key]),
                                    buffer);
    ft_append_text(buffer, "}");
    ft_append_text(buffer, ",\"focus\":{\"offset\":");
    qx_json_write_number(offset, buffer);
    write_number_member("scale", p->asked->ppi * p->asked->bin, buffer);
    ft_append_text(buffer, ",\"source\":\"probe\"");
    write_optics_at(p, offset, buffer);
    write_number_member("expected", p->asked->centre_steps, buffer);
    ft_append_text(buffer, ",\"peak\":");
    qx_json_write(peak, buffer);
    ft_append_text(buffer, ",\"top\":");
    write_json_or_null(qx_json_get(d, "top"), buffer);
    ft_append_text(buffer, ",\"check\":null}");
    ft_append_text(buffer, ",\"act\":\"focus\",\"calibration\":0");
  } else if(p->is_single_pass) {
    write_last_focus_kept(p, half, buffer, &say);
  } else {
    ft_append_format(
      buffer, ",\"act\":\"drop\",\"calibration\":%s",
      qx_json_is_js_truthy(qx_json_get(d, "edge")) ? "1" : "null");
    ft_append_text(&say, ": ");
    write_as_js_text(qx_json_get(d, "none"), &say, false);
    ft_append_text(&say, " Not scanned; Confirm sends them again.");
  }
  ft_append_text(buffer, ",\"say\":");
  qx_json_write_string(said, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

static char* answer(const char* decide_json, size_t length,
                    const qx_plan_probe_asked* asked, const char* frames_said,
                    bool is_single_pass, ft_err* error) {
  qx_json* d = parse(decide_json, length, error);
  if(d == NULL) return NULL;
  char* text = NULL;
  if(qx_json_is_object(d) == false) {
    ft_fail(error, "answer: the focus probe's result is no object");
  } else {
    answer_parts p = {d, frames_said, asked, is_single_pass};
    text = qx_write_into_new_text(write_answer, &p, error);
  }
  qx_json_free(d);
  return text;
}

char* qx_plan_answer(const char* decide_json, size_t length,
                     const qx_plan_probe_asked* asked, const char* frames_said,
                     ft_err* error) {
  return answer(decide_json, length, asked, frames_said, false, error);
}

char* qx_plan_single_pass_answer(const char* decide_json, size_t length,
                                 const qx_plan_probe_asked* asked,
                                 const char* frames_said, ft_err* error) {
  return answer(decide_json, length, asked, frames_said, true, error);
}

typedef struct probe_step {
  const qx_json* sweep;
  const qx_json* more;
  double crops_arrived;
  double crops_measured;
} probe_step;

static const qx_json* offset_of_crop(const probe_step* step, double crop) {
  double index = 1;
  for(const qx_json* m = step->sweep->first; m != NULL; m = m->next, index++)
    if(index == crop) return m;
  if(step->more == NULL || step->more->type != QX_JSON_ARRAY) return NULL;
  for(const qx_json* m = step->more->first; m != NULL; m = m->next, index++)
    if(index == crop) return m;
  return NULL;
}

static int32_t write_step(const void* context, ft_text_buffer* buffer,
                          ft_err* error) {
  const probe_step* step = context;
  ft_append_text(buffer, "{\"measure\":[");
  for(double crop = step->crops_measured + 1; crop <= step->crops_arrived;
      crop++) {
    const qx_json* offset = offset_of_crop(step, crop);
    if(offset == NULL)
      return ft_fail(error, "focus probe: crop %.17g has no offset", crop);
    if(crop > step->crops_measured + 1) ft_append_text(buffer, ",");
    ft_append_text(buffer, "[");
    qx_json_write_number(crop, buffer);
    ft_append_text(buffer, ",");
    qx_json_write(offset, buffer);
    ft_append_text(buffer, "]");
  }
  ft_append_text(buffer, "]}");
  return 0;
}

static double count_or_0(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER && value->number > 0
           ? value->number
           : 0;
}

char* qx_plan_probe_step(const char* text, size_t length, ft_err* error) {
  qx_json* in = parse(text, length, error);
  if(in == NULL) return NULL;
  probe_step step = {qx_json_get(in, "sweep"), qx_json_get(in, "more"),
                     count_or_0(qx_json_get(in, "crops")),
                     count_or_0(qx_json_get(in, "measured"))};
  char* out = NULL;
  if(step.sweep == NULL || step.sweep->type != QX_JSON_ARRAY) {
    ft_fail(error,
            "its focus probe waits for an answer this page cannot give "
            "(the probe was sent from another page)");
  } else {
    out = qx_write_into_new_text(write_step, &step, error);
  }
  qx_json_free(in);
  return out;
}

typedef struct frame_names_context {
  const char* prefix;
  const char* nn;
} frame_names_context;

static void append_json_string_of(const frame_names_context* names,
                                  ft_text_buffer* buffer, int suffix) {
  char text[QX_PLAN_FRAME_NAME_BYTES];
  if(suffix > 1)
    snprintf(text, sizeof text, "%s%s_%d", names->prefix, names->nn, suffix);
  else
    snprintf(text, sizeof text, "%s%s", names->prefix, names->nn);
  qx_json_write_string(text, buffer);
}

static int32_t write_names(const void* context, ft_text_buffer* buffer,
                           ft_err* error) {
  (void)error;
  const frame_names_context* names = context;
  ft_append_text(buffer, "{\"names\":[");
  for(int k = 1; k <= MOST_FILE_BASES_PER_FRAME; k++) {
    if(k > 1) ft_append_text(buffer, ",");
    append_json_string_of(names, buffer, k);
  }
  ft_append_text(buffer, "],\"full\":");
  char full[QX_PLAN_FRAME_NAME_BYTES + 32];
  snprintf(full, sizeof full, "library: too many %s%s files", names->prefix,
           names->nn);
  qx_json_write_string(full, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

char* qx_plan_frame_names(const char* prefix, double frame) {
  char nn[40];
  ft_text_buffer buffer = {nn + 1, sizeof nn - 1, 0};
  qx_json_write_js_number(frame, &buffer);
  const char* from = nn + 1;
  if(buffer.length < 2) {
    nn[0] = '0';
    from = nn;
  }
  char kept_prefix[QX_PLAN_FRAME_PREFIX_BYTES];
  snprintf(kept_prefix, sizeof kept_prefix, "%s", prefix != NULL ? prefix : "");
  frame_names_context names = {kept_prefix, from};
  return qx_write_into_new_text(write_names, &names, NULL);
}

double qx_plan_split_cut(double x, double width, double hover_cut_x,
                         double last_tap_frame, double last_tap_x,
                         double frame) {
  if(hover_cut_x > x && hover_cut_x < x + width) return hover_cut_x;
  if(last_tap_frame == frame && last_tap_x > x && last_tap_x < x + width)
    return last_tap_x;
  return x + width / 2;
}
