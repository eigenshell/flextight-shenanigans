/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_command.h"
#include "qx_cli_engine.h"
#include "qx_cli_focusmap.h"
#include "qx_cli_tasks.h"
#include "test/ftest.h"

#define ANSWER_DOFS 1
#define ANSWER_PLANNED 2
#define TASK_ID 7
#define NAME_PAST_ITS_BYTES                                              \
  "a-name-longer-than-the-ninety-six-bytes-a-posted-task-keeps-for-its-" \
  "name-so-it-cannot-be-tracked-by-qx"

typedef struct fake_sancho {
  const char* planned_json;
  int posts;
  int deletes;
  char deleted_path[64];
} fake_sancho;

static fake_sancho sancho;

static qx_json* parsed(const char* text) {
  return qx_json_parse(text, strlen(text), NULL);
}

static qx_cli_exchange reply_with(int32_t status, const char* body,
                                  qx_cli_reply* reply) {
  reply->status_code = status;
  reply->body_length = strlen(body);
  reply->body = malloc(reply->body_length + 1);
  memcpy(reply->body, body, reply->body_length + 1);
  return QX_CLI_EXCHANGED;
}

qx_cli_exchange qx_cli_client_request(qx_cli_client* client, const char* method,
                                      const char* path,
                                      const char* token_or_empty,
                                      qx_cli_reply* reply, ft_err* error) {
  (void)client, (void)token_or_empty, (void)error;
  if(strcmp(method, "DELETE") == 0) {
    sancho.deletes++;
    snprintf(sancho.deleted_path, sizeof sancho.deleted_path, "%s", path);
    return reply_with(200, "{}", reply);
  }
  return reply_with(200, "{\"tasks\":[]}", reply);
}

qx_cli_exchange qx_cli_client_send(qx_cli_client* client, const char* method,
                                   const char* path, const char* token_or_empty,
                                   const char* json_body, qx_cli_reply* reply,
                                   ft_err* error) {
  (void)client, (void)method, (void)path, (void)token_or_empty;
  (void)json_body, (void)error;
  sancho.posts++;
  return reply_with(202, "{\"id\":7}", reply);
}

void qx_cli_reply_free(qx_cli_reply* reply) {
  free(reply->body);
  reply->body = NULL;
}

qx_json* qx_cli_engine_queue(ftw* engine, const char* name,
                             qx_write_function* write, const void* context,
                             ft_err* error) {
  (void)engine, (void)write, (void)context, (void)error;
  if(strcmp(name, "table") == 0) return parsed("{\"todo\":[]}");
  if(strcmp(name, "post") == 0)
    return parsed("[{\"frames\":[1],\"rescan\":[]}]");
  return parsed("{\"delete\":[]}");
}

qx_json* qx_cli_engine_json_answer(ftw* engine, int status, const char* what,
                                   ft_err* error) {
  (void)engine, (void)error;
  if(strcmp(what, "tasks") == 0) return parsed("[{}]");
  return parsed(status == ANSWER_PLANNED ? sancho.planned_json : "{}");
}

char* qx_cli_engine_text_or_null(const ftw* engine) {
  (void)engine;
  char* text = malloc(1);
  if(text != NULL) text[0] = '\0';
  return text;
}

qx_json* qx_cli_engine_ask(ftw* engine, qx_cli_engine_call* call,
                           const char* name, qx_write_function* write,
                           const void* context, ft_err* error) {
  (void)engine, (void)call, (void)name, (void)write, (void)context;
  ft_fail(error, "not asked here");
  return NULL;
}

qx_json* qx_cli_scan_file_facts(qx_cli_scan_file* file, ft_err* error) {
  (void)file, (void)error;
  return parsed("{\"holder\":\"strip\"}");
}

const char* qx_cli_scan_file_text_or_empty(const qx_cli_scan_file* file,
                                           const char* key) {
  (void)file, (void)key;
  return "";
}

int32_t qx_cli_scan_file_change(qx_cli_scan_file* file,
                                qx_write_function* write_change,
                                const void* context, ft_err* error) {
  (void)file, (void)write_change, (void)context, (void)error;
  return 0;
}

int32_t qx_cli_scan_file_save(qx_cli_scan_file* file, ft_err* error) {
  (void)file, (void)error;
  return 0;
}

int32_t qx_cli_focusmap_boot(qx_cli_client* client, const char* token,
                             ftw* engine, ft_err* error) {
  (void)client, (void)token, (void)engine, (void)error;
  return 0;
}

void qx_cli_frames_write_plan_spec(const qx_cli_frames_plan* plan,
                                   ft_text_buffer* out) {
  (void)plan;
  ft_append_text(out, "{}");
}

void qx_cli_frames_write_decisions(const qx_cli_frames* frames,
                                   ft_text_buffer* out) {
  (void)frames;
  ft_append_text(out, "[]");
}

void qx_cli_print_json_line(const char* event, const qx_cli_json_field* fields,
                            size_t field_count) {
  (void)event, (void)fields, (void)field_count;
}

double qx_cli_number_member_or_zero(const qx_json* object, const char* key) {
  const qx_json* member = qx_json_get(object, key);
  return member != NULL && member->type == QX_JSON_NUMBER ? member->number : 0;
}

const char* ftw_error(const ftw* w) {
  (void)w;
  return "";
}

int ftw_focus_strip_load(ftw* w, const char* strip_focus_or_null,
                         size_t strip_focus_bytes) {
  (void)w, (void)strip_focus_or_null, (void)strip_focus_bytes;
  return 0;
}

int ftw_focusmap_use(ftw* w, const char* holder) {
  (void)w, (void)holder;
  return 0;
}

int ftw_plan_frames(ftw* w, const char* text, size_t n) {
  (void)w, (void)text, (void)n;
  return 0;
}

int ftw_plan_load(ftw* w, const char* planned_job_text, size_t text_bytes) {
  (void)w, (void)planned_job_text, (void)text_bytes;
  return 0;
}

int ftw_plan_dofs(ftw* w, const char* preview_txt, size_t n) {
  (void)w, (void)preview_txt, (void)n;
  return ANSWER_DOFS;
}

int ftw_plan_task(ftw* w, const char* text, size_t n) {
  (void)w, (void)text, (void)n;
  return ANSWER_PLANNED;
}

int ftw_tasks(ftw* w, const char* strip) {
  (void)w, (void)strip;
  return 0;
}

int ftw_window(ftw* w, const char* call, size_t call_n, const char* text,
               size_t n) {
  (void)w, (void)call, (void)call_n, (void)text, (void)n;
  return -1;
}

static int32_t post_planned(const char* planned_json, qx_cli_posted* posted) {
  memset(&sancho, 0, sizeof sancho);
  sancho.planned_json = planned_json;
  qx_cli_client client;
  memset(&client, 0, sizeof client);
  qx_cli_scan_file scan;
  memset(&scan, 0, sizeof scan);
  qx_cli_frames frames;
  memset(&frames, 0, sizeof frames);
  qx_cli_tasks_poster poster = {&client, "token", NULL, &scan,
                                &frames, "",      false};
  ft_err error = {""};
  return qx_cli_tasks_post(&poster, posted, &error);
}

static void test_a_task_it_can_keep_is_posted_and_kept(void) {
  qx_cli_posted posted;
  memset(&posted, 0, sizeof posted);
  CHECK(post_planned("{\"record\":{\"name\":\"strip@1\",\"body\":{}}}",
                     &posted) == 0);
  CHECK(sancho.posts == 1);
  CHECK(posted.count == 1);
  CHECK(posted.tasks[0].id == TASK_ID);
  CHECK(strcmp(posted.tasks[0].name, "strip@1") == 0);
  qx_cli_tasks_free(&posted);
}

static void test_no_task_is_posted_past_the_tasks_it_keeps(void) {
  qx_cli_posted* posted = calloc(1, sizeof *posted);
  posted->count = QX_CLI_TASKS_MAX;
  CHECK(post_planned("{\"record\":{\"name\":\"strip@1\",\"body\":{}}}",
                     posted) != 0);
  CHECK(sancho.posts == 0);
  CHECK(posted->count == QX_CLI_TASKS_MAX);
  free(posted);
}

static void test_no_task_is_posted_without_a_name_it_keeps(void) {
  qx_cli_posted posted;
  memset(&posted, 0, sizeof posted);
  CHECK(post_planned("{\"record\":{\"name\":\"" NAME_PAST_ITS_BYTES
                     "\",\"body\":{}}}",
                     &posted) != 0);
  CHECK(sancho.posts == 0);
  CHECK(post_planned("{\"record\":{\"body\":{}}}", &posted) != 0);
  CHECK(sancho.posts == 0);
  CHECK(posted.count == 0);
}

int main(void) {
  test_a_task_it_can_keep_is_posted_and_kept();
  test_no_task_is_posted_past_the_tasks_it_keeps();
  test_no_task_is_posted_without_a_name_it_keeps();
  return TEST_DONE();
}
