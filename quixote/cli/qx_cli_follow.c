/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_follow.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_command.h"
#include "qx_cli_dmax.h"
#include "qx_cli_engine.h"
#include "qx_cli_focusmap.h"
#include "qx_cli_preview.h"
#include "qx_cli_white.h"
#include "qx_text.h"

#define PROBE_BAND_NUMBERS 8
#define NO_LINES_KEPT (-1)
#define FIRST_BAND_BUFFER_BYTES 65536

typedef struct follow_call {
  const qx_json* record;
} follow_call;

typedef struct band_call {
  const qx_json* band;
  double px;
  size_t bytes;
} band_call;

typedef struct found_call {
  const qx_json* record;
} found_call;

typedef struct check_change {
  const qx_json* frames;
  const qx_json* check;
} check_change;

static const char* what_of(const qx_cli_follow* follow) {
  return follow->facts.task->name;
}

static void write_member_or_null(const qx_json* object, const char* key,
                                 ft_text_buffer* out) {
  const qx_json* value = qx_json_get(object, key);
  if(value != NULL) {
    qx_json_write(value, out);
  } else {
    ft_append_text(out, "null");
  }
}

static int32_t write_follow_call(const void* context, ft_text_buffer* out,
                                 ft_err* error) {
  (void)error;
  const follow_call* call = context;
  ft_append_text(out, "{\"task\":{\"name\":");
  write_member_or_null(call->record, "name", out);
  ft_append_text(out, ",\"kind\":\"scan\",\"srv\":\"queued\",\"bucket\":");
  write_member_or_null(call->record, "bucket", out);
  ft_append_text(out, ",\"body\":");
  write_member_or_null(call->record, "body", out);
  ft_append_text(out, ",\"src\":");
  write_member_or_null(call->record, "src", out);
  ft_append_text(out, "}}");
  return 0;
}

static double number_or_0(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER ? value->number : 0;
}

static qx_json* ask_probe_band_or_null(ftw* engine, const qx_json* numbers) {
  double band[PROBE_BAND_NUMBERS] = {0};
  uint32_t count = 0;
  for(const qx_json* n = numbers->first;
      n != NULL && count < PROBE_BAND_NUMBERS; n = n->next) {
    band[count++] = number_or_0(n);
  }
  ft_err ignored = {""};
  return qx_cli_engine_json_answer(
    engine,
    ftw_probe_band(engine, band[0], band[1], band[2], band[3], band[4], band[5],
                   band[6], band[7]),
    "probe band", &ignored);
}

static void ask_the_checks(qx_cli_follow* follow) {
  follow_call call = {follow->facts.task->record};
  ft_err error = {""};
  qx_json* checks =
    qx_cli_engine_ask(follow->facts.engine, ftw_window, "follow",
                      write_follow_call, &call, &error);
  const qx_json* edge = qx_json_get(checks, "edge");
  const qx_json* band = qx_json_get(checks, "probe_band");
  if(qx_json_is_object(edge)) follow->edge = qx_json_new_copy(edge);
  if(band != NULL && band->type == QX_JSON_ARRAY) {
    follow->has_band_check = true;
    follow->band = ask_probe_band_or_null(follow->facts.engine, band);
  }
  qx_json_free(checks);
}

void qx_cli_follow_begin(qx_cli_follow* follow,
                         const qx_cli_follow_facts* facts) {
  memset(follow, 0, sizeof *follow);
  follow->facts = *facts;
  qx_cli_parts_begin(&follow->parts, facts->engine);
  ask_the_checks(follow);
  if(follow->edge == NULL && follow->has_band_check == false) {
    qx_cli_parts_keep_lines_of(&follow->parts, NO_LINES_KEPT);
  }
}

static void say_edge(qx_cli_follow* follow, const char* result) {
  ftw* engine = follow->facts.engine;
  const char* what = what_of(follow);
  ft_err error = {""};
  qx_json* said = qx_cli_engine_json_answer(
    engine, ftw_edge_said(engine, what, strlen(what), result, strlen(result)),
    "edge check", &error);
  const qx_json* lines = qx_json_get(said, "said");
  for(const qx_json* line = lines != NULL ? lines->first : NULL; line != NULL;
      line = line->next) {
    if(line->type == QX_JSON_STRING) fprintf(stderr, "qx: %s\n", line->string);
  }
  qx_json_free(said);
}

static int32_t engine_text(ftw* engine, int status, char** text,
                           ft_err* error) {
  if(status < 0) return ft_fail(error, "%s", ftw_error(engine));
  *text = qx_cli_engine_text_or_null(engine);
  return *text != NULL ? 0 : ft_fail(error, "out of memory");
}

static int32_t begin_the_edge(qx_cli_follow* follow, const qx_cli_part* part,
                              ft_err* error) {
  ftw* engine = follow->facts.engine;
  const qx_cli_part* calibrated =
    qx_cli_parts_calibration_of(&follow->parts, part);
  if(calibrated->cal_length == 0) {
    return ft_fail(error, "no calibration before the image");
  }
  if(follow->facts.holder_type[0] != '\0' &&
     ftw_focusmap_use(engine, follow->facts.holder_type) < 0) {
    return ft_fail(error, "%s", ftw_error(engine));
  }
  const char* meta = follow->facts.preview_meta;
  if(ftw_edge_begin(engine,
                    (int)number_or_0(qx_json_get(follow->edge, "bucket")),
                    (const unsigned short*)(const void*)calibrated->cal,
                    calibrated->cal_length, part->header, part->header_length,
                    number_or_0(qx_json_get(follow->edge, "along_mm")),
                    meta[0] != '\0' ? meta : NULL, strlen(meta)) < 0) {
    return ft_fail(error, "%s", ftw_error(engine));
  }
  follow->is_edge_begun = true;
  return 0;
}

static void check_the_edge(qx_cli_follow* follow, const qx_cli_part* part,
                           const uint8_t* lines, size_t length) {
  if(follow->edge == NULL || follow->is_edge_bad) return;
  ftw* engine = follow->facts.engine;
  ft_err error = {""};
  char* result = NULL;
  int32_t status = 0;
  if(follow->is_edge_begun == false) {
    status = begin_the_edge(follow, part, &error);
  }
  if(status == 0) {
    status = engine_text(
      engine,
      ftw_edge_lines(engine, (const unsigned short*)(const void*)lines, length),
      &result, &error);
  }
  if(status == 0) {
    say_edge(follow, result);
  } else {
    follow->is_edge_bad = true;
    fprintf(stderr, "qx: %s: edge check: %s (not checked)\n", what_of(follow),
            error.message);
  }
  free(result);
}

static void end_the_edge(qx_cli_follow* follow) {
  if(follow->is_edge_begun == false || follow->is_edge_bad) return;
  ftw* engine = follow->facts.engine;
  ft_err error = {""};
  char* result = NULL;
  char* line = NULL;
  const char* strip = follow->facts.scan->place.id;
  int32_t status = engine_text(engine, ftw_edge_end(engine), &result, &error);
  if(status == 0) {
    say_edge(follow, result);
    status = engine_text(
      engine, ftw_edge_join_strip(engine, strip, strlen(strip)), &line, &error);
  }
  if(status == 0 && line[0] != '\0') {
    qx_cli_focusmap_put_line(follow->facts.client, follow->facts.token, line);
  }
  if(status != 0) {
    fprintf(stderr, "qx: %s: edge check: %s (not checked)\n", what_of(follow),
            error.message);
  }
  free(result);
  free(line);
}

static void collect_the_band(qx_cli_follow* follow, const uint8_t* lines,
                             size_t length, size_t line_bytes) {
  uint32_t count = (uint32_t)(length / line_bytes);
  double first = number_or_0(qx_json_get(follow->band, "y0"));
  double rows = number_or_0(qx_json_get(follow->band, "ny"));
  double from = fmax(first, follow->lines_seen);
  double to = fmin(first + rows, (double)follow->lines_seen + count);
  if(follow->band == NULL || to <= from) return;
  size_t start = (size_t)(from - follow->lines_seen) * line_bytes;
  size_t bytes = (size_t)(to - from) * line_bytes;
  if(follow->band_lines_length + bytes > follow->band_lines_capacity) {
    size_t capacity = follow->band_lines_capacity == 0
                        ? FIRST_BAND_BUFFER_BYTES
                        : follow->band_lines_capacity;
    while(capacity < follow->band_lines_length + bytes) capacity *= 2;
    uint8_t* grown = realloc(follow->band_lines, capacity);
    if(grown == NULL) {
      follow->is_broken = true;
      return;
    }
    follow->band_lines = grown;
    follow->band_lines_capacity = capacity;
  }
  memcpy(follow->band_lines + follow->band_lines_length, lines + start, bytes);
  follow->band_lines_length += bytes;
}

static void take_window_lines(qx_cli_follow* follow) {
  qx_cli_parts* parts = &follow->parts;
  const qx_cli_part* part = &parts->parts[QX_CLI_PART_WINDOW_CROP];
  size_t line_bytes = parts->window_line_bytes;
  if(parts->window_lines_length == 0 || line_bytes == 0) return;
  check_the_edge(follow, part, parts->window_lines, parts->window_lines_length);
  if(follow->has_band_check) {
    collect_the_band(follow, parts->window_lines, parts->window_lines_length,
                     line_bytes);
  }
  follow->lines_seen += (uint32_t)(parts->window_lines_length / line_bytes);
  qx_cli_parts_forget_window_lines(parts);
}

static int32_t write_found_call(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const found_call* call = context;
  ft_append_text(out, "{\"bucket\":");
  write_member_or_null(call->record, "bucket", out);
  ft_append_text(out, ",\"scan\":");
  write_member_or_null(call->record, "scan", out);
  ft_append_text(out, ",\"found\":");
  write_member_or_null(call->record, "found", out);
  ft_append_text(out, "}");
  return 0;
}

static void put_the_probes_peak_into_the_map(qx_cli_follow* follow) {
  ftw* engine = follow->facts.engine;
  int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS];
  qx_cli_engine_local_clock(clock);
  ft_err error = {""};
  found_call call = {follow->facts.task->record};
  char* text = NULL;
  char* line = NULL;
  int day = ftw_day(engine, (const int*)clock, QX_CLI_ENGINE_CLOCK_PARTS);
  int32_t status = 0;
  if(day < 0) {
    status = ft_fail(&error, "%s", ftw_error(engine));
  } else {
    text = qx_write_into_new_text(write_found_call, &call, &error);
    status = text != NULL ? 0 : -1;
  }
  if(status == 0) {
    status =
      engine_text(engine, ftw_focusmap_found(engine, text, strlen(text), day),
                  &line, &error);
  }
  if(status == 0) {
    qx_cli_focusmap_put_line(follow->facts.client, follow->facts.token, line);
  } else {
    fprintf(stderr, "qx: %s: focus map not updated: %s\n", what_of(follow),
            error.message);
  }
  free(text);
  free(line);
}

static int32_t write_band_call(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const band_call* call = context;
  ft_append_text(out, "{\"band\":");
  if(call->band != NULL) {
    qx_json_write(call->band, out);
  } else {
    ft_append_text(out, "null");
  }
  ft_append_text(out, ",\"px\":");
  qx_json_write_js_number(call->px, out);
  ft_append_format(out, ",\"bytes\":%lu}", (unsigned long)call->bytes);
  return 0;
}

static double region_sharpness(qx_cli_follow* follow, const qx_json* region,
                               const qx_cli_part* part, ft_err* error) {
  ftw* engine = follow->facts.engine;
  const qx_cli_part* calibrated =
    qx_cli_parts_calibration_of(&follow->parts, part);
  char* meta = qx_cli_preview_header_or_standard(engine, part->header, error);
  if(meta == NULL) return NAN;
  qx_json* sharp = qx_cli_engine_json_answer(
    engine,
    ftw_region_sharpness(
      engine, (const unsigned short*)(const void*)follow->band_lines,
      follow->band_lines_length,
      (const unsigned short*)(const void*)calibrated->cal,
      calibrated->cal_length, part->has_faul ? (const char*)part->faul : NULL,
      part->faul_length, meta, strlen(meta),
      (int)number_or_0(qx_json_get(region, "x0")),
      (int)number_or_0(qx_json_get(region, "nx"))),
    "band", error);
  free(meta);
  const qx_json* score = qx_json_get(sharp, "sharp");
  double result =
    score != NULL && score->type == QX_JSON_NUMBER ? score->number : NAN;
  qx_json_free(sharp);
  return result;
}

static double band_score_or_nan(qx_cli_follow* follow) {
  const qx_cli_part* part = &follow->parts.parts[QX_CLI_PART_WINDOW_CROP];
  band_call call = {
    follow->band,
    qx_cli_record_header_number_or_0(part->header, part->header_length, "px"),
    follow->band_lines_length};
  ft_err error = {""};
  qx_json* answer = qx_cli_engine_ask(follow->facts.engine, ftw_window, "band",
                                      write_band_call, &call, &error);
  const qx_json* region = qx_json_get(answer, "region");
  double score = qx_json_is_object(region)
                   ? region_sharpness(follow, region, part, &error)
                   : NAN;
  qx_json_free(answer);
  return score;
}

static int32_t write_check_change(const void* context, ft_text_buffer* out,
                                  ft_err* error) {
  (void)error;
  const check_change* change = context;
  ft_append_text(out, "{\"op\":\"check\",\"frames\":");
  qx_json_write(change->frames, out);
  ft_append_text(out, ",\"check\":");
  if(change->check != NULL) {
    qx_json_write(change->check, out);
  } else {
    ft_append_text(out, "null");
  }
  ft_append_text(out, "}");
  return 0;
}

static void check_only_for_the_record(qx_cli_follow* follow) {
  ftw* engine = follow->facts.engine;
  const qx_json* record = follow->facts.task->record;
  char* found = qx_json_to_text(qx_json_get(record, "found"));
  double score = band_score_or_nan(follow);
  ft_err error = {""};
  qx_json* checked =
    found != NULL
      ? qx_cli_engine_json_answer(
          engine, ftw_probe_check(engine, score, found, strlen(found)),
          "probe check", &error)
      : NULL;
  free(found);
  check_change change = {qx_json_get(record, "frames"),
                         qx_json_get(checked, "check")};
  if(qx_cli_scan_file_change(follow->facts.scan, write_check_change, &change,
                             &error) != 0 ||
     qx_cli_scan_file_save(follow->facts.scan, &error) != 0) {
    fprintf(stderr, "qx: %s: focus check: %s\n", what_of(follow),
            error.message);
  }
  qx_json_free(checked);
}

static void end_the_band(qx_cli_follow* follow) {
  const qx_json* found = qx_json_get(follow->facts.task->record, "found");
  if(follow->has_band_check == false ||
     follow->has_window_part == false ||
     qx_json_is_js_truthy(found) == false) {
    return;
  }
  put_the_probes_peak_into_the_map(follow);
  check_only_for_the_record(follow);
}

static void take_first_image(qx_cli_follow* follow) {
  if(follow->is_first_image_taken) return;
  follow->is_first_image_taken = true;
  qx_cli_white_say_if_clipped(what_of(follow), follow->facts.engine,
                              &follow->parts,
                              &follow->parts.parts[QX_CLI_PART_WINDOW_CROP]);
  qx_cli_dmax_measure_fresh(follow->facts.client, follow->facts.token,
                            follow->facts.engine, &follow->parts,
                            &follow->parts.parts[QX_CLI_PART_WINDOW_CROP],
                            follow->facts.scan->place.id);
}

void qx_cli_follow_take(qx_cli_follow* follow, const qx_cli_record* record) {
  if(follow->is_broken) return;
  ft_err error = {""};
  if(qx_cli_parts_take(&follow->parts, record, &error) != 0) {
    follow->is_broken = true;
    fprintf(stderr, "qx: %s: %s (focus not checked)\n", what_of(follow),
            error.message);
    return;
  }
  bool is_window = follow->parts.current_crop == QX_CLI_PART_WINDOW_CROP;
  if(record->type == QX_CLI_RECORD_IMAGE && is_window) {
    follow->has_window_part = true;
    take_first_image(follow);
    take_window_lines(follow);
  }
  if(record->type == QX_CLI_RECORD_END &&
     qx_cli_record_ends_task_data(record)) {
    end_the_edge(follow);
    end_the_band(follow);
  }
}

void qx_cli_follow_free(qx_cli_follow* follow) {
  qx_cli_parts_free(&follow->parts);
  qx_json_free(follow->edge);
  qx_json_free(follow->band);
  free(follow->band_lines);
  memset(follow, 0, sizeof *follow);
}
