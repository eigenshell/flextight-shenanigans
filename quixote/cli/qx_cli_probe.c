/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_probe.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "qx_cli_command.h"
#include "qx_cli_engine.h"
#include "qx_cli_part.h"
#include "qx_cli_preview.h"
#include "qx_cli_record.h"
#include "qx_cli_replay.h"
#include "qx_json.h"
#include "qx_text.h"

#define HTTP_OK 200
#define HTTP_NO_CONTENT 204
#define PATH_BYTES 64
#define PROBE_CROPS_MAX (QX_CLI_PART_CROPS - 1)
#define QUEUE_LOOK_EVERY_MS 100
#define NS_PER_MS 1000000

typedef struct probe_run {
  const qx_cli_probe_facts* facts;
  const qx_json* window;
  const qx_json* sweep;
  double offsets[PROBE_CROPS_MAX];
  double scores[PROBE_CROPS_MAX];
  uint32_t measured;
  double more[PROBE_CROPS_MAX];
  uint32_t more_count;
} probe_run;

typedef enum queue_state {
  QUEUE_WAITING,
  QUEUE_NOT_YET,
  QUEUE_ENDED
} queue_state;

typedef struct step_call {
  const probe_run* run;
  double crops;
} step_call;

typedef struct crop_read {
  qx_cli_parts parts;
  uint32_t crop;
} crop_read;

typedef struct focus_record {
  const qx_json* focus;
  const probe_run* run;
} focus_record;

static const char* what_of(const probe_run* run) {
  return run->facts->task->name;
}

static const qx_json* record_of(const probe_run* run) {
  return run->facts->task->record;
}

static double number_or_0(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NUMBER ? value->number : 0;
}

static bool is_stop_asked(const probe_run* run) {
  return qx_cli_is_stop_asked(run->facts->stop);
}

static void wait_a_moment(void) {
  struct timespec pause = {0, (long)QUEUE_LOOK_EVERY_MS * NS_PER_MS};
  while(nanosleep(&pause, &pause) != 0 && errno == EINTR) {
  }
}

static bool is_ended_state(const char* state) {
  return strcmp(state, "done") == 0 ||
         strcmp(state, "failed") == 0 ||
         strcmp(state, "stopped") == 0;
}

static queue_state read_the_task(probe_run* run, double* crops, ft_err* error) {
  qx_cli_reply reply;
  if(qx_cli_client_request(run->facts->client, "GET", "/api/tasks", "", &reply,
                           error) != QX_CLI_EXCHANGED) {
    return QUEUE_ENDED;
  }
  qx_json* queue = qx_json_parse(reply.body, reply.body_length, NULL);
  const qx_json* tasks = qx_json_get(queue, "tasks");
  queue_state result = QUEUE_NOT_YET;
  if(reply.status_code != HTTP_OK || tasks == NULL) {
    ft_fail(error, "GET /api/tasks: %d", reply.status_code);
    result = QUEUE_ENDED;
  }
  const qx_json* task = NULL;
  for(const qx_json* item = tasks != NULL ? tasks->first : NULL;
      item != NULL && task == NULL; item = item->next) {
    if(qx_cli_number_member_or_zero(item, "id") == run->facts->task->id) {
      task = item;
    }
  }
  const char* state = qx_cli_text_member_or_empty(task, "state");
  if(result == QUEUE_NOT_YET && task == NULL) {
    ft_fail(error, "the scanner holds the task no more");
    result = QUEUE_ENDED;
  } else if(result == QUEUE_NOT_YET && is_ended_state(state)) {
    const char* reason = qx_cli_text_member_or_empty(task, "reason");
    ft_fail(error, "the task %s%s%s", state, reason[0] != '\0' ? ": " : "",
            reason);
    result = QUEUE_ENDED;
  } else if(result == QUEUE_NOT_YET && strcmp(state, "waiting") == 0) {
    *crops = qx_cli_number_member_or_zero(task, "crops");
    result = QUEUE_WAITING;
  }
  qx_json_free(queue);
  qx_cli_reply_free(&reply);
  return result;
}

static void write_numbers(const double* numbers, uint32_t count,
                          ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(uint32_t index = 0; index < count; index++) {
    if(index > 0) ft_append_text(out, ",");
    qx_json_write_js_number(numbers[index], out);
  }
  ft_append_text(out, "]");
}

static void write_sharp(const probe_run* run, ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(uint32_t index = 0; index < run->measured; index++) {
    ft_append_text(out, index > 0 ? ",[" : "[");
    qx_json_write_js_number(run->offsets[index], out);
    ft_append_text(out, ",");
    qx_json_write_js_number(run->scores[index], out);
    ft_append_text(out, "]");
  }
  ft_append_text(out, "]");
}

static int32_t write_sharp_call(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  write_sharp(context, out);
  return 0;
}

static int32_t write_step_call(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const step_call* call = context;
  ft_append_text(out, "{\"sweep\":");
  if(call->run->sweep != NULL) {
    qx_json_write(call->run->sweep, out);
  } else {
    ft_append_text(out, "null");
  }
  ft_append_text(out, ",\"more\":");
  write_numbers(call->run->more, call->run->more_count, out);
  ft_append_text(out, ",\"crops\":");
  qx_json_write_js_number(call->crops, out);
  ft_append_format(out, ",\"measured\":%u}", (unsigned)call->run->measured);
  return 0;
}

static qx_json* ask_the_step(probe_run* run, double crops, ft_err* error) {
  step_call call = {run, crops};
  char* text = qx_write_into_new_text(write_step_call, &call, error);
  if(text == NULL) return NULL;
  ftw* engine = run->facts->engine;
  int status = ftw_probe_step(engine, text, strlen(text));
  free(text);
  return qx_cli_engine_json_answer(engine, status, "focus probe", error);
}

static qx_cli_replay_step take_crop_record(void* context,
                                           const qx_cli_record* record,
                                           ft_err* error) {
  crop_read* read = context;
  if(qx_cli_parts_take(&read->parts, record, error) != 0) {
    return QX_CLI_REPLAY_BROKEN;
  }
  if(qx_cli_record_ends_crop(record, read->crop)) return QX_CLI_REPLAY_ENOUGH;
  if(qx_cli_record_ends_task_data(record)) {
    ft_fail(error, "crop %u: the data ended before it", (unsigned)read->crop);
    return QX_CLI_REPLAY_BROKEN;
  }
  return QX_CLI_REPLAY_MORE;
}

static int32_t read_the_crop(probe_run* run, crop_read* read, ft_err* error) {
  qx_cli_spool* spool = run->facts->spool;
  qx_cli_replay_source source = {
    spool, spool->path, run->facts->stop, take_crop_record, NULL, read};
  switch(qx_cli_replay(&source, error)) {
    case QX_CLI_REPLAY_DONE:
      return 0;
    case QX_CLI_REPLAY_RAN_OUT:
      return ft_fail(error, "crop %u: no data", (unsigned)read->crop);
    case QX_CLI_REPLAY_STOPPED:
      return ft_fail(error, "stopped");
    case QX_CLI_REPLAY_FAILED:
      break;
  }
  return -1;
}

static int32_t measure_the_crop(probe_run* run, const crop_read* read,
                                double offset, ft_err* error) {
  ftw* engine = run->facts->engine;
  const qx_cli_part* part = &read->parts.parts[read->crop];
  const qx_cli_part* calibrated =
    qx_cli_parts_calibration_of(&read->parts, part);
  if(calibrated->cal_length == 0) {
    return ft_fail(error, "crop %u: no calibration", (unsigned)read->crop);
  }
  char* meta = qx_cli_preview_header_or_standard(engine, part->header, error);
  if(meta == NULL) return -1;
  qx_json* added = qx_cli_engine_json_answer(
    engine,
    ftw_probe_add(engine, offset,
                  (const unsigned short*)(const void*)read->parts.window_lines,
                  read->parts.window_lines_length,
                  (const unsigned short*)(const void*)calibrated->cal,
                  calibrated->cal_length,
                  part->has_faul ? (const char*)part->faul : NULL,
                  part->faul_length, meta, strlen(meta)),
    "focus probe", error);
  free(meta);
  if(added == NULL) return -1;
  int32_t result = 0;
  if(run->measured >= PROBE_CROPS_MAX) {
    result = ft_fail(error, "more crops than a probe takes");
  } else {
    run->offsets[run->measured] = offset;
    run->scores[run->measured] = number_or_0(qx_json_get(added, "sharp"));
    run->measured++;
  }
  qx_json_free(added);
  return result;
}

static int32_t measure_each_crop(probe_run* run, const qx_json* measure,
                                 ft_err* error) {
  ftw* engine = run->facts->engine;
  char* sharp = qx_write_into_new_text(write_sharp_call, run, error);
  if(sharp == NULL) return -1;
  int replayed = ftw_probe_replay(engine, sharp, strlen(sharp));
  free(sharp);
  if(replayed < 0) return ft_fail(error, "%s", ftw_error(engine));
  int32_t result = 0;
  for(const qx_json* pair = measure->first; pair != NULL && result == 0;
      pair = pair->next) {
    crop_read read;
    qx_cli_parts_begin(&read.parts, engine);
    read.crop = (uint32_t)number_or_0(pair->first);
    qx_cli_parts_keep_lines_of(&read.parts, (int32_t)read.crop);
    double offset = number_or_0(pair->first != NULL ? pair->first->next : NULL);
    result = read.crop > 0 && read.crop <= PROBE_CROPS_MAX
               ? read_the_crop(run, &read, error)
               : ft_fail(error, "crop %u: not a probe's", (unsigned)read.crop);
    if(result == 0) result = measure_the_crop(run, &read, offset, error);
    qx_cli_parts_free(&read.parts);
  }
  return result;
}

static int32_t send_to_the_task(probe_run* run, const char* method,
                                const char* path_after_id, const qx_json* body,
                                ft_err* error) {
  char path[PATH_BYTES];
  snprintf(path, sizeof path, "/api/tasks/%u%s", (unsigned)run->facts->task->id,
           path_after_id);
  char* text = body != NULL ? qx_json_to_text(body) : NULL;
  if(body != NULL && text == NULL) return ft_fail(error, "out of memory");
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    text != NULL ? qx_cli_client_send(run->facts->client, method, path,
                                      run->facts->token, text, &reply, error)
                 : qx_cli_client_request(run->facts->client, method, path,
                                         run->facts->token, &reply, error);
  free(text);
  if(exchange != QX_CLI_EXCHANGED) return -1;
  int32_t result = 0;
  if(reply.status_code < HTTP_OK || reply.status_code > HTTP_NO_CONTENT) {
    result = ft_fail(error, "%s %s: %d %.*s", method, path, reply.status_code,
                     (int)reply.body_length, reply.body);
  }
  qx_cli_reply_free(&reply);
  return result;
}

static qx_json* ask_the_answer(probe_run* run, ft_err* error) {
  ftw* engine = run->facts->engine;
  const qx_json* record = record_of(run);
  const char* what = what_of(run);
  return qx_cli_engine_json_answer(
    engine,
    ftw_probe_answer(engine, number_or_0(qx_json_get(run->window, "ppi")),
                     number_or_0(qx_json_get(run->window, "bin")),
                     number_or_0(qx_json_get(record, "scan")),
                     number_or_0(qx_json_get(record, "width")),
                     number_or_0(qx_json_get(record, "reference")),
                     (int)number_or_0(qx_json_get(record, "lean")),
                     number_or_0(qx_json_get(record, "dof")), what,
                     strlen(what)),
    "focus probe", error);
}

static void check_the_calibration(probe_run* run, bool is_no_peak_in_reach) {
  ftw* engine = run->facts->engine;
  int status =
    ftw_focus_calibration(engine, number_or_0(qx_json_get(run->window, "ppi")),
                          (int)number_or_0(qx_json_get(run->window, "bin")));
  char* verdict = status < 0 ? NULL : qx_cli_engine_text_or_null(engine);
  if(verdict == NULL || ftw_calibration_said(engine, verdict, strlen(verdict),
                                             is_no_peak_in_reach ? 1 : 0) < 0) {
    fprintf(stderr, "qx: %s: calibration check: %s\n", what_of(run),
            ftw_error(engine));
  } else if(ftw_out_len(engine) > 0) {
    fprintf(stderr, "qx: %.*s\n", (int)ftw_out_len(engine),
            (const char*)ftw_out(engine));
  }
  free(verdict);
}

static int32_t write_focus_with_crops(const void* context, ft_text_buffer* out,
                                      ft_err* error) {
  (void)error;
  const focus_record* call = context;
  ft_append_text(out, "{");
  for(const qx_json* member = call->focus->first; member != NULL;
      member = member->next) {
    if(strcmp(member->key, "crops") == 0) continue;
    qx_json_write_string(member->key, out);
    ft_append_text(out, ":");
    qx_json_write(member, out);
    ft_append_text(out, ",");
  }
  ft_append_text(out, "\"crops\":");
  write_sharp(call->run, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t record_the_focus(probe_run* run, const qx_json* answer,
                                ft_err* error) {
  focus_record call = {qx_json_get(answer, "focus"), run};
  if(qx_json_is_object(call.focus) == false) {
    return ft_fail(error, "the answer has no focus");
  }
  char* text = qx_write_into_new_text(write_focus_with_crops, &call, error);
  qx_json* focus =
    text != NULL ? qx_json_parse(text, strlen(text), error) : NULL;
  free(text);
  if(focus == NULL) return -1;
  int32_t result = qx_cli_tasks_record_focus(
    run->facts->scan, focus, qx_json_get(record_of(run), "frames"), error);
  qx_json_free(focus);
  return result;
}

static int32_t put_the_strip_focus(probe_run* run, const qx_json* answer,
                                   ft_err* error) {
  const qx_json* record = record_of(run);
  int32_t frame = (int32_t)number_or_0(qx_json_get(record, "frame"));
  if(frame == 0) return 0;
  ftw* engine = run->facts->engine;
  if(ftw_focus_strip_put(engine, frame,
                         number_or_0(qx_json_get(record, "band")),
                         (int)number_or_0(qx_json_get(record, "bucket")),
                         number_or_0(qx_json_get(answer, "peak")),
                         number_or_0(qx_json_get(answer, "top"))) < 0) {
    return ft_fail(error, "strip focus: %s", ftw_error(engine));
  }
  char* text = qx_cli_engine_text_or_null(engine);
  if(text == NULL) return ft_fail(error, "out of memory");
  int32_t result =
    qx_cli_scan_file_set_text(run->facts->scan, "focus", text, error);
  free(text);
  return result == 0 ? qx_cli_scan_file_save(run->facts->scan, error) : -1;
}

static void say_the_answer(const qx_json* answer) {
  const char* said = qx_cli_text_member_or_empty(answer, "say");
  if(said[0] != '\0') fprintf(stderr, "qx: %s\n", said);
}

static int32_t take_the_focus(probe_run* run, const qx_json* answer,
                              ft_err* error) {
  qx_json* found = qx_json_new_copy(qx_json_get(answer, "found"));
  if(found == NULL ||
     qx_json_set(run->facts->task->record, "found", found) != 0) {
    return ft_fail(error, "out of memory");
  }
  if(send_to_the_task(run, "PUT", "/focus", qx_json_get(answer, "focus_body"),
                      error) != 0 ||
     put_the_strip_focus(run, answer, error) != 0) {
    return -1;
  }
  say_the_answer(answer);
  if(record_the_focus(run, answer, error) != 0) return -1;
  check_the_calibration(run, false);
  return 0;
}

static int32_t sweep_more(probe_run* run, const qx_json* answer,
                          ft_err* error) {
  const qx_json* body = qx_json_get(answer, "focus_body");
  const qx_json* sweep = qx_json_get(body, "sweep");
  for(const qx_json* offset = sweep != NULL ? sweep->first : NULL;
      offset != NULL; offset = offset->next) {
    if(run->more_count >= PROBE_CROPS_MAX) {
      return ft_fail(error, "more crops than a probe takes");
    }
    run->more[run->more_count++] = number_or_0(offset);
  }
  return send_to_the_task(run, "PUT", "/focus", body, error);
}

static void drop_the_task(probe_run* run) {
  ft_err error = {""};
  run->facts->task->is_closed = true;
  if(send_to_the_task(run, "DELETE", "", NULL, &error) != 0) {
    fprintf(stderr, "qx: %s: not deleted: %s\n", what_of(run), error.message);
  }
}

typedef enum answer_act { ANSWER_SWEEP, ANSWER_FOCUS, ANSWER_DROP } answer_act;

static answer_act act_of(const qx_json* answer) {
  const qx_json* act = qx_json_get(answer, "act");
  if(qx_json_string_is(act, "sweep")) return ANSWER_SWEEP;
  if(qx_json_string_is(act, "focus")) return ANSWER_FOCUS;
  return ANSWER_DROP;
}

static qx_cli_probe_outcome take_the_answer(probe_run* run,
                                            const qx_json* answer,
                                            bool* is_answered, ft_err* error) {
  switch(act_of(answer)) {
    case ANSWER_SWEEP:
      return sweep_more(run, answer, error) == 0 ? QX_CLI_PROBE_FOCUSED
                                                 : QX_CLI_PROBE_DROPPED;
    case ANSWER_FOCUS:
      *is_answered = true;
      return take_the_focus(run, answer, error) == 0 ? QX_CLI_PROBE_FOCUSED
                                                     : QX_CLI_PROBE_DROPPED;
    case ANSWER_DROP:
      break;
  }
  *is_answered = true;
  drop_the_task(run);
  const char* said = qx_cli_text_member_or_empty(answer, "say");
  fprintf(stderr, "qx: %s\n", said);
  const qx_json* calibration = qx_json_get(answer, "calibration");
  if(calibration != NULL && calibration->type != QX_JSON_NULL) {
    check_the_calibration(run, qx_json_is_js_truthy(calibration));
  }
  return QX_CLI_PROBE_DROPPED;
}

static qx_cli_probe_outcome answer_once(probe_run* run, double crops,
                                        bool* is_answered, ft_err* error) {
  qx_json* step = ask_the_step(run, crops, error);
  const qx_json* measure = qx_json_get(step, "measure");
  qx_cli_probe_outcome outcome = QX_CLI_PROBE_FOCUSED;
  if(step == NULL) {
    outcome = QX_CLI_PROBE_DROPPED;
  } else if(measure != NULL && measure->first != NULL) {
    qx_json* answer = measure_each_crop(run, measure, error) == 0
                        ? ask_the_answer(run, error)
                        : NULL;
    outcome = answer != NULL ? take_the_answer(run, answer, is_answered, error)
                             : QX_CLI_PROBE_DROPPED;
    qx_json_free(answer);
  }
  qx_json_free(step);
  return outcome;
}

static qx_cli_probe_outcome give_up(probe_run* run, const ft_err* error) {
  if(run->facts->task->is_closed) return QX_CLI_PROBE_DROPPED;
  fprintf(stderr, "qx: %s: focus: %s: not scanned\n", what_of(run),
          error->message);
  drop_the_task(run);
  return QX_CLI_PROBE_DROPPED;
}

qx_cli_probe_outcome qx_cli_probe_answer(const qx_cli_probe_facts* facts) {
  probe_run run;
  memset(&run, 0, sizeof run);
  run.facts = facts;
  const qx_json* body = qx_json_get(facts->task->record, "body");
  run.window = qx_json_get(body, "window");
  run.sweep = qx_json_get(qx_json_get(body, "focus"), "sweep");
  bool is_answered = false;
  while(is_answered == false) {
    if(is_stop_asked(&run)) return QX_CLI_PROBE_STOPPED;
    ft_err error = {""};
    double crops = 0;
    switch(read_the_task(&run, &crops, &error)) {
      case QUEUE_NOT_YET:
        wait_a_moment();
        continue;
      case QUEUE_ENDED:
        return give_up(&run, &error);
      case QUEUE_WAITING:
        break;
    }
    if(answer_once(&run, crops, &is_answered, &error) != QX_CLI_PROBE_FOCUSED) {
      return is_stop_asked(&run) ? QX_CLI_PROBE_STOPPED : give_up(&run, &error);
    }
    if(is_answered == false) wait_a_moment();
  }
  return facts->task->is_closed ? QX_CLI_PROBE_DROPPED : QX_CLI_PROBE_FOCUSED;
}
