/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_tasks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_command.h"
#include "qx_cli_engine.h"
#include "qx_json.h"

#define HTTP_OK 200
#define HTTP_ACCEPTED 202
#define HTTP_QUEUE_FULL 507

typedef struct post_call {
  const qx_cli_frames* frames;
  const qx_json* todo;
} post_call;

typedef struct group_plan {
  const qx_cli_frames* frames;
  int32_t numbers[QX_CLI_FRAMES_MAX];
  uint32_t count;
  const qx_json* rescan;
} group_plan;

typedef struct task_call {
  const qx_json* task;
  const qx_cli_posted* posted;
  const group_plan* group;
  const qx_json* dofs;
} task_call;

typedef struct focus_change {
  const qx_json* focus;
  const qx_json* frames;
} focus_change;

static void write_number_list(const int32_t* numbers, uint32_t count,
                              ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(uint32_t index = 0; index < count; index++) {
    ft_append_format(out, "%s%d", index > 0 ? "," : "", (int)numbers[index]);
  }
  ft_append_text(out, "]");
}

static void write_page_facts(const qx_cli_frames* frames, ft_text_buffer* out) {
  ft_append_text(out, "\"frames\":");
  write_number_list(frames->numbers, frames->count, out);
  ft_append_text(out, ",\"dec\":");
  qx_cli_frames_write_decisions(frames, out);
  ft_append_text(out,
                 ",\"landed\":[],\"rescan\":[],\"scanning\":[],\"failed\":[],"
                 "\"tasks\":[]");
}

static int32_t write_table_call(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  ft_append_text(out, "{");
  write_page_facts(context, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t write_post_call(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const post_call* call = context;
  ft_append_text(out, "{");
  write_page_facts(call->frames, out);
  ft_append_text(out, ",\"todo\":");
  qx_json_write(call->todo, out);
  ft_append_text(out, "}");
  return 0;
}

static qx_json* ask_groups_to_post(const qx_cli_tasks_poster* poster,
                                   ft_err* error) {
  qx_json* table = qx_cli_engine_queue(poster->engine, "table",
                                       write_table_call, poster->frames, error);
  if(table == NULL) return NULL;
  post_call call = {poster->frames, qx_json_get(table, "todo")};
  qx_json* groups =
    qx_cli_engine_queue(poster->engine, "post", write_post_call, &call, error);
  qx_json_free(table);
  return groups;
}

static char* holder_type_or_null(const qx_cli_tasks_poster* poster,
                                 ft_err* error) {
  qx_json* facts = qx_cli_scan_file_facts(poster->scan, error);
  if(facts == NULL) return NULL;
  const qx_json* holder = qx_json_get(facts, "holder");
  char* type = NULL;
  if(holder == NULL ||
     holder->type != QX_JSON_STRING ||
     holder->string_length == 0) {
    const qx_json* note =
      qx_json_get(qx_json_get(poster->scan->scan, "holder"), "note");
    ft_fail(error, "pick the holder (--holder): %s (cannot plan)",
            note != NULL && note->type == QX_JSON_STRING ? note->string
                                                         : "none read");
  } else {
    type = malloc(holder->string_length + 1);
    if(type != NULL) memcpy(type, holder->string, holder->string_length + 1);
    if(type == NULL) ft_fail(error, "out of memory");
  }
  qx_json_free(facts);
  return type;
}

static char* get_text_or_null(const qx_cli_tasks_poster* poster,
                              const char* path, ft_err* error) {
  qx_cli_reply reply;
  if(qx_cli_client_request(poster->client, "GET", path, poster->token, &reply,
                           error) != QX_CLI_EXCHANGED) {
    return NULL;
  }
  char* text = NULL;
  if(reply.status_code == HTTP_OK) {
    text = malloc(reply.body_length + 1);
    if(text != NULL) {
      memcpy(text, reply.body, reply.body_length);
      text[reply.body_length] = '\0';
    }
  }
  qx_cli_reply_free(&reply);
  return text;
}

int32_t qx_cli_tasks_load_focus_map(const qx_cli_tasks_poster* poster,
                                    ft_err* error) {
  char* map = get_text_or_null(poster, "/api/focusmap", error);
  char* status = get_text_or_null(poster, "/api/focusmap/status", error);
  const char* map_or_empty = map != NULL ? map : "";
  const char* status_or_null = status != NULL ? status : "null";
  int result =
    ftw_focusmap_boot(poster->engine, map_or_empty, strlen(map_or_empty),
                      status_or_null, strlen(status_or_null));
  free(map);
  free(status);
  if(result < 0) {
    return ft_fail(error, "focus map: %s", ftw_error(poster->engine));
  }
  if(ftw_out_len(poster->engine) > 0) {
    fprintf(stderr, "qx: %.*s\n", (int)ftw_out_len(poster->engine),
            (const char*)ftw_out(poster->engine));
  }
  const char* strip_focus =
    qx_cli_scan_file_text_or_empty(poster->scan, "focus");
  if(ftw_focus_strip_load(poster->engine, strip_focus, strlen(strip_focus)) <
     0) {
    return ft_fail(error, "strip focus: %s", ftw_error(poster->engine));
  }
  return 0;
}

static int32_t write_group_plan(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const group_plan* group = context;
  qx_cli_frames_plan plan = {group->frames, group->numbers, group->count, false,
                             false};
  qx_cli_frames_write_plan_spec(&plan, out);
  return 0;
}

static qx_json* plan_the_group(const qx_cli_tasks_poster* poster,
                               const group_plan* group, const char* holder,
                               ft_err* error) {
  ftw* engine = poster->engine;
  if(ftw_focusmap_use(engine, holder) < 0) {
    ft_fail(error, "focus map: %s", ftw_error(engine));
    return NULL;
  }
  char* spec = qx_write_into_new_text(write_group_plan, group, error);
  if(spec == NULL) return NULL;
  int status = ftw_plan_frames(engine, spec, strlen(spec));
  free(spec);
  char* job = status < 0 ? NULL : qx_cli_engine_text_or_null(engine);
  if(job == NULL || ftw_plan_load(engine, job, strlen(job)) < 0) {
    free(job);
    ft_fail(error, "plan: %s", ftw_error(engine));
    return NULL;
  }
  free(job);
  return qx_cli_engine_json_answer(
    engine, ftw_plan_dofs(engine, poster->meta, strlen(poster->meta)), "plan",
    error);
}

static void write_posted_names(const qx_cli_posted* posted,
                               ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(uint32_t index = 0; index < posted->count; index++) {
    if(index > 0) ft_append_text(out, ",");
    qx_json_write_string(posted->tasks[index].name, out);
  }
  ft_append_text(out, "]");
}

static int32_t write_task_call(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const task_call* call = context;
  ft_append_text(out, "{\"task\":");
  qx_json_write(call->task, out);
  ft_append_text(out, ",\"open\":");
  write_posted_names(call->posted, out);
  ft_append_text(out, ",\"wins\":[],\"rescan\":");
  qx_json_write(call->group->rescan, out);
  ft_append_text(out, ",\"dofs\":");
  qx_json_write(call->dofs, out);
  ft_append_text(out, ",\"asked\":");
  write_number_list(call->group->numbers, call->group->count, out);
  ft_append_text(out, "}");
  return 0;
}

static qx_json* ask_task_to_post(ftw* engine, const task_call* call,
                                 ft_err* error) {
  char* text = qx_write_into_new_text(write_task_call, call, error);
  if(text == NULL) return NULL;
  int status = ftw_plan_task(engine, text, strlen(text));
  free(text);
  return qx_cli_engine_json_answer(engine, status, "plan", error);
}

static int32_t keep_posted(qx_cli_posted* posted, uint32_t id,
                           const qx_json* record, ft_err* error) {
  if(posted->count >= QX_CLI_TASKS_MAX) return ft_fail(error, "too many tasks");
  qx_cli_posted_task* task = &posted->tasks[posted->count];
  memset(task, 0, sizeof *task);
  task->id = id;
  const qx_json* name = qx_json_get(record, "name");
  const qx_json* keys = qx_json_get(record, "keys");
  if(name == NULL ||
     name->type != QX_JSON_STRING ||
     name->string_length >= sizeof task->name) {
    return ft_fail(error, "plan: a task without a name");
  }
  snprintf(task->name, sizeof task->name, "%s", name->string);
  const qx_json* frames = qx_json_get(record, "frames");
  for(const qx_json* n = frames != NULL ? frames->first : NULL;
      n != NULL && task->frame_count < QX_CLI_FRAMES_MAX; n = n->next) {
    if(n->type == QX_JSON_NUMBER) {
      task->frames[task->frame_count++] = (int32_t)n->number;
    }
  }
  const char* keys_text =
    keys != NULL && keys->type == QX_JSON_STRING ? keys->string : "";
  task->keys = malloc(strlen(keys_text) + 1);
  if(task->keys == NULL) return ft_fail(error, "out of memory");
  memcpy(task->keys, keys_text, strlen(keys_text) + 1);
  posted->count++;
  return 0;
}

static int32_t write_focus_change(const void* context, ft_text_buffer* out,
                                  ft_err* error) {
  (void)error;
  const focus_change* change = context;
  ft_append_text(out, "{");
  for(const qx_json* member = change->focus->first; member != NULL;
      member = member->next) {
    if(strcmp(member->key, "op") == 0 || strcmp(member->key, "frames") == 0) {
      continue;
    }
    qx_json_write_string(member->key, out);
    ft_append_text(out, ":");
    qx_json_write(member, out);
    ft_append_text(out, ",");
  }
  ft_append_text(out, "\"op\":\"focus\",\"frames\":");
  qx_json_write(change->frames, out);
  ft_append_text(out, "}");
  return 0;
}

static void say_task_posted(const qx_cli_tasks_poster* poster,
                            const qx_cli_posted_task* task) {
  if(poster->is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_NUMBER, NULL, task->id, NULL},
      {"kind", QX_CLI_FIELD_TEXT, "scan", 0, NULL},
      {"name", QX_CLI_FIELD_TEXT, task->name, 0, NULL}};
    qx_cli_print_json_line("task", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: %s: task %u\n", task->name, (unsigned)task->id);
}

typedef enum post_answer {
  POST_TAKEN,
  POST_QUEUE_FULL,
  POST_REFUSED
} post_answer;

static post_answer send_the_task(const qx_cli_tasks_poster* poster,
                                 const qx_json* planned, uint32_t* id,
                                 ft_err* error) {
  const qx_json* record = qx_json_get(planned, "record");
  char* body = qx_json_to_text(qx_json_get(record, "body"));
  if(body == NULL) {
    ft_fail(error, "out of memory");
    return POST_REFUSED;
  }
  qx_cli_reply reply;
  qx_cli_exchange exchange = qx_cli_client_send(
    poster->client, "POST", "/api/tasks", poster->token, body, &reply, error);
  free(body);
  if(exchange != QX_CLI_EXCHANGED) return POST_REFUSED;
  qx_json* answer = qx_json_parse(reply.body, reply.body_length, NULL);
  *id = (uint32_t)qx_cli_number_member_or_zero(answer, "id");
  post_answer result = POST_TAKEN;
  if(reply.status_code == HTTP_QUEUE_FULL) {
    result = POST_QUEUE_FULL;
  } else if(reply.status_code != HTTP_ACCEPTED || *id == 0) {
    ft_fail(error, "POST /api/tasks: %d %.*s", reply.status_code,
            (int)reply.body_length, reply.body);
    result = POST_REFUSED;
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

static bool is_a_focus_probe(const qx_json* planned) {
  const qx_json* focus =
    qx_json_get(qx_json_get(qx_json_get(planned, "record"), "body"), "focus");
  return qx_json_get(focus, "sweep") != NULL;
}

static int32_t take_what_the_plan_says(const qx_cli_tasks_poster* poster,
                                       const qx_json* planned, ft_err* error) {
  const qx_json* say = qx_json_get(planned, "say");
  if(say != NULL && say->type == QX_JSON_STRING && say->string_length > 0) {
    fprintf(stderr, "qx: %s\n", say->string);
  }
  const qx_json* focus = qx_json_get(planned, "focus");
  if(qx_json_is_object(focus) == false) return 0;
  focus_change change = {focus,
                         qx_json_get(qx_json_get(planned, "record"), "frames")};
  return qx_cli_scan_file_change(poster->scan, write_focus_change, &change,
                                 error);
}

typedef enum group_outcome {
  GROUP_POSTED,
  GROUP_QUEUE_FULL,
  GROUP_FAILED
} group_outcome;

static group_outcome post_one_task(const qx_cli_tasks_poster* poster,
                                   const qx_json* planned,
                                   qx_cli_posted* posted, ft_err* error) {
  if(is_a_focus_probe(planned)) {
    ft_fail(error,
            "the scan needs a focus probe first, which qx does not do yet: "
            "scan it from the page");
    return GROUP_FAILED;
  }
  uint32_t id = 0;
  switch(send_the_task(poster, planned, &id, error)) {
    case POST_TAKEN:
      break;
    case POST_QUEUE_FULL: {
      const qx_json* full = qx_json_get(planned, "full");
      fprintf(stderr, "qx: %s\n",
              full != NULL && full->type == QX_JSON_STRING ? full->string
                                                           : "queue full");
      return GROUP_QUEUE_FULL;
    }
    case POST_REFUSED:
      return GROUP_FAILED;
  }
  if(keep_posted(posted, id, qx_json_get(planned, "record"), error) != 0) {
    return GROUP_FAILED;
  }
  say_task_posted(poster, &posted->tasks[posted->count - 1]);
  return take_what_the_plan_says(poster, planned, error) == 0 ? GROUP_POSTED
                                                              : GROUP_FAILED;
}

static group_outcome post_the_group(const qx_cli_tasks_poster* poster,
                                    const group_plan* group, const char* holder,
                                    qx_cli_posted* posted, ft_err* error) {
  qx_json* dofs = plan_the_group(poster, group, holder, error);
  qx_json* tasks =
    dofs != NULL
      ? qx_cli_engine_json_answer(
          poster->engine, ftw_tasks(poster->engine, poster->scan->scan_id),
          "tasks", error)
      : NULL;
  group_outcome outcome = tasks != NULL ? GROUP_POSTED : GROUP_FAILED;
  for(const qx_json* task = tasks != NULL ? tasks->first : NULL;
      task != NULL && outcome == GROUP_POSTED; task = task->next) {
    task_call call = {task, posted, group, dofs};
    qx_json* planned = ask_task_to_post(poster->engine, &call, error);
    if(planned == NULL) {
      outcome = GROUP_FAILED;
    } else if(planned->type != QX_JSON_NULL) {
      outcome = post_one_task(poster, planned, posted, error);
    }
    qx_json_free(planned);
  }
  qx_json_free(tasks);
  qx_json_free(dofs);
  return outcome;
}

static void read_group(const qx_json* entry, const qx_cli_frames* frames,
                       group_plan* group) {
  memset(group, 0, sizeof *group);
  group->frames = frames;
  group->rescan = qx_json_get(entry, "rescan");
  const qx_json* numbers = qx_json_get(entry, "frames");
  for(const qx_json* n = numbers != NULL ? numbers->first : NULL;
      n != NULL && group->count < QX_CLI_FRAMES_MAX; n = n->next) {
    if(n->type == QX_JSON_NUMBER) {
      group->numbers[group->count++] = (int32_t)n->number;
    }
  }
}

int32_t qx_cli_tasks_post(const qx_cli_tasks_poster* poster,
                          qx_cli_posted* posted, ft_err* error) {
  memset(posted, 0, sizeof *posted);
  char* holder = holder_type_or_null(poster, error);
  if(holder == NULL) return -1;
  qx_json* groups = ask_groups_to_post(poster, error);
  group_outcome outcome = groups != NULL ? GROUP_POSTED : GROUP_FAILED;
  for(const qx_json* entry = groups != NULL ? groups->first : NULL;
      entry != NULL && outcome == GROUP_POSTED; entry = entry->next) {
    group_plan group;
    read_group(entry, poster->frames, &group);
    outcome = post_the_group(poster, &group, holder, posted, error);
  }
  qx_json_free(groups);
  free(holder);
  posted->is_queue_full = outcome == GROUP_QUEUE_FULL;
  return outcome == GROUP_FAILED ? -1 : 0;
}

int32_t qx_cli_tasks_find_planned(ftw* engine, const char* strip,
                                  const char* holder, const char* name,
                                  qx_cli_posted_task* found, ft_err* error) {
  if(ftw_focusmap_use(engine, holder) < 0) {
    return ft_fail(error, "focus map: %s", ftw_error(engine));
  }
  qx_json* tasks =
    qx_cli_engine_json_answer(engine, ftw_tasks(engine, strip), "tasks", error);
  if(tasks == NULL) return -1;
  int32_t result = ft_fail(error,
                           "%s: the scan's job plans no such window (it "
                           "changed since): not written",
                           name);
  for(const qx_json* task = tasks->first; task != NULL; task = task->next) {
    const qx_json* task_name = qx_json_get(task, "name");
    if(qx_json_string_is(task_name, name) == false) continue;
    qx_cli_posted posted;
    memset(&posted, 0, sizeof posted);
    qx_json* record = qx_json_new_copy(qx_json_get(task, "task"));
    result = record != NULL ? 0 : ft_fail(error, "out of memory");
    if(result == 0 &&
       qx_json_set(record, "keys",
                   qx_json_new_copy(qx_json_get(task, "keys"))) != 0) {
      result = ft_fail(error, "out of memory");
    }
    if(result == 0) result = keep_posted(&posted, 0, record, error);
    qx_json_free(record);
    if(result == 0) *found = posted.tasks[0];
    break;
  }
  qx_json_free(tasks);
  return result;
}

void qx_cli_tasks_free(qx_cli_posted* posted) {
  for(uint32_t index = 0; index < posted->count; index++) {
    free(posted->tasks[index].keys);
    posted->tasks[index].keys = NULL;
  }
  posted->count = 0;
}
