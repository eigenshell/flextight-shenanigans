/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_scan.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ftweb.h"
#include "qx_cli_data.h"
#include "qx_cli_keeper.h"
#include "qx_cli_library.h"
#include "qx_cli_preview.h"
#include "qx_cli_spool.h"
#include "qx_text.h"

#define HTTP_OK 200
#define HTTP_ACCEPTED 202
#define HTTP_NOT_FOUND 404
#define AUTOMATIC_HOLDER "auto"
#define PREVIEW_SPOOL_NAME "strip"
#define SCAN_ID_BYTES 64
#define VERSION_BYTES 64
#define PATH_BYTES 64
#define DATE_BYTES 48
#define TIME_PARTS 6
#define FIRST_YEAR_OF_STRUCT_TM 1900
#define SPOOL_LOOK_EVERY_MS 100
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000

typedef struct reading_thread {
  qx_cli_client client;
  qx_cli_data_task task;
  volatile sig_atomic_t is_stop_asked;
  qx_cli_data_outcome outcome;
  ft_err error;
  pthread_t thread;
  bool is_running;
} reading_thread;

typedef struct scan_run {
  qx_cli_client* client;
  const qx_cli_scan_options* options;
  ftw* engine;
  qx_cli_session session;
  bool is_slide;
  char version[VERSION_BYTES];
  uint32_t boot;
  char scan_id[SCAN_ID_BYTES];
  char* scan_json;
  uint32_t task_id;
  char spool_path[QX_CLI_SPOOL_PATH_BYTES];
} scan_run;

typedef struct engine_outcome {
  bool is_stopped;
  bool has_failed;
  ft_err error;
} engine_outcome;

typedef struct new_scan_arguments {
  const int32_t* created;
  const char* version;
  const qx_cli_scan_options* options;
} new_scan_arguments;

typedef struct name_arguments {
  const char* date;
  const char* names_json;
} name_arguments;

static char* engine_text_or_null(const ftw* engine) {
  size_t length = ftw_out_len(engine);
  char* text = malloc(length + 1);
  if(text == NULL) return NULL;
  memcpy(text, ftw_out(engine), length);
  text[length] = '\0';
  return text;
}

static qx_json* engine_json_or_null(const ftw* engine) {
  return qx_json_parse((const char*)ftw_out(engine), ftw_out_len(engine), NULL);
}

static void wait_ms(uint32_t milliseconds) {
  struct timespec pause = {(time_t)(milliseconds / MS_PER_SECOND),
                           (long)(milliseconds % MS_PER_SECOND) * NS_PER_MS};
  while(nanosleep(&pause, &pause) != 0 && errno == EINTR) {
  }
}

static bool is_stop_asked(const scan_run* run) {
  return qx_cli_is_stop_asked(run->options->stop);
}

static qx_cli_exit refuse_choice(const char* what, const char* given,
                                 const char* also_allowed, const qx_json* list,
                                 const char* key) {
  fprintf(stderr, "qx: %s %s: not one of%s", what, given, also_allowed);
  for(const qx_json* item = list != NULL ? list->first : NULL; item != NULL;
      item = item->next) {
    fprintf(stderr, " %s", qx_cli_text_member_or_empty(item, key));
  }
  fprintf(stderr, "\n");
  return QX_CLI_EXIT_BAD_COMMAND_LINE;
}

static const qx_json* find_named(const qx_json* list, const char* key,
                                 const char* name) {
  for(const qx_json* item = list != NULL ? list->first : NULL; item != NULL;
      item = item->next) {
    if(strcmp(qx_cli_text_member_or_empty(item, key), name) == 0) return item;
  }
  return NULL;
}

static qx_cli_exit check_holder(scan_run* run) {
  if(strcmp(run->options->holder, AUTOMATIC_HOLDER) == 0) {
    return QX_CLI_EXIT_OK;
  }
  if(ftw_holders(run->engine) != 0) {
    fprintf(stderr, "qx: holders: %s\n", ftw_error(run->engine));
    return QX_CLI_EXIT_FAILED;
  }
  qx_json* holders = engine_json_or_null(run->engine);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(find_named(holders, "name", run->options->holder) == NULL) {
    result = refuse_choice("holder", run->options->holder, " " AUTOMATIC_HOLDER,
                           holders, "name");
  }
  qx_json_free(holders);
  return result;
}

static qx_cli_exit check_emulsion(scan_run* run) {
  if(ftw_emulsions(run->engine) != 0) {
    fprintf(stderr, "qx: emulsions: %s\n", ftw_error(run->engine));
    return QX_CLI_EXIT_FAILED;
  }
  qx_json* emulsions = engine_json_or_null(run->engine);
  const qx_json* emulsion = find_named(emulsions, "id", run->options->emulsion);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(emulsion == NULL) {
    result =
      refuse_choice("emulsion", run->options->emulsion, "", emulsions, "id");
  } else {
    run->is_slide =
      strcmp(qx_cli_text_member_or_empty(emulsion, "mode"), "slide") == 0;
  }
  qx_json_free(emulsions);
  return result;
}

static qx_cli_exit check_choices(scan_run* run) {
  qx_cli_exit result = check_holder(run);
  if(result == QX_CLI_EXIT_OK) result = check_emulsion(run);
  if(result != QX_CLI_EXIT_OK) return result;
  if(ftw_resolutions(run->engine, &run->options->ppi, 1) != 0) {
    fprintf(stderr, "qx: --ppi: %s\n", ftw_error(run->engine));
    return QX_CLI_EXIT_BAD_COMMAND_LINE;
  }
  ft_err error = {""};
  if(qx_cli_library_check(run->options->library_folder, run->engine, &error) !=
     0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  return QX_CLI_EXIT_OK;
}

static qx_cli_exit get_json(scan_run* run, const char* path,
                            const char* token_or_empty, qx_json** answer) {
  ft_err error = {""};
  qx_cli_reply reply;
  *answer = NULL;
  qx_cli_exchange exchange = qx_cli_client_request(
    run->client, "GET", path, token_or_empty, &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_cli_exit result = QX_CLI_EXIT_OK;
  *answer = qx_json_parse(reply.body, reply.body_length, NULL);
  if(reply.status_code != HTTP_OK || qx_json_is_object(*answer) == false) {
    char request[PATH_BYTES + 8];
    snprintf(request, sizeof request, "GET %s", path);
    result = qx_cli_say_unexpected_reply(request, &reply);
    qx_json_free(*answer);
    *answer = NULL;
  }
  qx_cli_reply_free(&reply);
  return result;
}

static qx_cli_exit read_sancho_version(scan_run* run) {
  qx_json* status = NULL;
  qx_cli_exit result = get_json(run, "/api/status", "", &status);
  if(result != QX_CLI_EXIT_OK) return result;
  snprintf(run->version, sizeof run->version, "%s",
           qx_cli_text_member_or_empty(status, "version"));
  qx_json_free(status);
  return QX_CLI_EXIT_OK;
}

typedef int engine_loader(ftw* engine, const char* text, size_t length);

static void load_scanner_file(scan_run* run, const char* path,
                              engine_loader* load) {
  ft_err error = {""};
  qx_cli_reply reply;
  if(qx_cli_client_request(run->client, "GET", path, run->session.token, &reply,
                           &error) != QX_CLI_EXCHANGED) {
    fprintf(stderr, "qx: %s: %s\n", path, error.message);
    return;
  }
  if(reply.status_code == HTTP_OK &&
     load(run->engine, reply.body, reply.body_length) != 0) {
    fprintf(stderr, "qx: %s: %s\n", path, ftw_error(run->engine));
  } else if(reply.status_code != HTTP_OK &&
            reply.status_code != HTTP_NOT_FOUND) {
    fprintf(stderr, "qx: %s: %d\n", path, reply.status_code);
  }
  qx_cli_reply_free(&reply);
}

static qx_cli_exit check_scanner_free(scan_run* run) {
  qx_json* queue = NULL;
  qx_cli_exit result = get_json(run, "/api/tasks", "", &queue);
  if(result != QX_CLI_EXIT_OK) return result;
  run->boot = (uint32_t)qx_cli_number_member_or_zero(queue, "boot");
  const qx_json* tasks = qx_json_get(queue, "tasks");
  for(const qx_json* task = tasks != NULL ? tasks->first : NULL;
      task != NULL && result == QX_CLI_EXIT_OK; task = task->next) {
    const char* state = qx_cli_text_member_or_empty(task, "state");
    if(strcmp(state, "running") == 0 || strcmp(state, "waiting") == 0) {
      fprintf(stderr, "qx: the scanner is busy: %s %s\n",
              qx_cli_text_member_or_empty(task, "kind"),
              qx_cli_text_member_or_empty(task, "strip"));
      result = QX_CLI_EXIT_FAILED;
    }
  }
  qx_json_free(queue);
  return result;
}

static void read_local_clock(int32_t created[TIME_PARTS],
                             char date[DATE_BYTES]) {
  time_t now = time(NULL);
  struct tm local;
  localtime_r(&now, &local);
  created[0] = local.tm_year + FIRST_YEAR_OF_STRUCT_TM;
  created[1] = local.tm_mon + 1;
  created[2] = local.tm_mday;
  created[3] = local.tm_hour;
  created[4] = local.tm_min;
  created[5] = local.tm_sec;
  snprintf(date, DATE_BYTES, "%04d-%02d-%02d", (int)created[0], (int)created[1],
           (int)created[2]);
}

static int32_t write_name_arguments(const void* context, ft_text_buffer* buffer,
                                    ft_err* error) {
  (void)error;
  const name_arguments* arguments = context;
  ft_append_text(buffer, "{\"date\":");
  qx_json_write_string(arguments->date, buffer);
  ft_append_text(buffer, ",\"names\":");
  ft_append_text(buffer, arguments->names_json);
  ft_append_text(buffer, "}");
  return 0;
}

static int32_t write_new_scan_arguments(const void* context,
                                        ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  const new_scan_arguments* arguments = context;
  ft_append_text(buffer, "{\"created\":[");
  for(int32_t part = 0; part < TIME_PARTS; part++) {
    ft_append_format(buffer, "%s%d", part > 0 ? "," : "",
                     (int)arguments->created[part]);
  }
  ft_append_text(buffer, "],");
  qx_json_write_string("sancho", buffer);
  ft_append_text(buffer, ":");
  qx_json_write_string(arguments->version, buffer);
  ft_append_text(buffer, ",\"holder\":");
  qx_json_write_string(arguments->options->holder, buffer);
  ft_append_text(buffer, ",\"ppi\":");
  qx_json_write_js_number(arguments->options->ppi, buffer);
  ft_append_text(
    buffer, arguments->options->is_jpeg ? ",\"jpeg\":true" : ",\"jpeg\":false");
  ft_append_text(buffer, ",\"emulsion\":");
  qx_json_write_string(arguments->options->emulsion, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

static int32_t name_the_scan(scan_run* run, const char* date, ft_err* error) {
  char* names =
    qx_cli_library_scan_names_json(run->options->library_folder, error);
  if(names == NULL) return -1;
  name_arguments arguments = {date, names};
  char* text = qx_write_into_new_text(write_name_arguments, &arguments, error);
  free(names);
  if(text == NULL) return -1;
  int engine_result = ftw_library_view_name(run->engine, text, strlen(text));
  free(text);
  if(engine_result != 0) {
    return ft_fail(error, "scan name: %s", ftw_error(run->engine));
  }
  qx_json* name = engine_json_or_null(run->engine);
  int32_t result = 0;
  if(name == NULL ||
     name->type != QX_JSON_STRING ||
     strlen(name->string) >= sizeof run->scan_id) {
    result = ft_fail(error, "scan name: not a name");
  } else {
    snprintf(run->scan_id, sizeof run->scan_id, "%s", name->string);
  }
  qx_json_free(name);
  return result;
}

static int32_t check_scan_record(scan_run* run, const char* text,
                                 ft_err* error) {
  if(ftw_scan_check(run->engine, text, strlen(text)) != 0) {
    return ft_fail(error, "scan %s: %s", run->scan_id, ftw_error(run->engine));
  }
  if(ftw_out_len(run->engine) > 0) {
    return ft_fail(error, "scan %s: not written: %.*s", run->scan_id,
                   (int)ftw_out_len(run->engine),
                   (const char*)ftw_out(run->engine));
  }
  return 0;
}

static int32_t make_the_scan(scan_run* run, ft_err* error) {
  int32_t created[TIME_PARTS];
  char date[DATE_BYTES];
  read_local_clock(created, date);
  if(name_the_scan(run, date, error) != 0) return -1;
  new_scan_arguments arguments = {created, run->version, run->options};
  char* text =
    qx_write_into_new_text(write_new_scan_arguments, &arguments, error);
  if(text == NULL) return -1;
  int engine_result = ftw_scan_new(run->engine, text, strlen(text));
  free(text);
  if(engine_result != 0) {
    return ft_fail(error, "scan record: %s", ftw_error(run->engine));
  }
  run->scan_json = engine_text_or_null(run->engine);
  if(run->scan_json == NULL) return ft_fail(error, "out of memory");
  if(check_scan_record(run, run->scan_json, error) != 0) return -1;
  return qx_cli_library_add_scan(run->options->library_folder, run->scan_id,
                                 run->scan_json, error);
}

static void say_scan_made(const scan_run* run) {
  if(run->options->is_json) {
    qx_cli_json_field id = {"id", QX_CLI_FIELD_TEXT, run->scan_id, 0, NULL};
    qx_cli_print_json_line("scan", &id, 1);
  }
  fprintf(stderr, "qx: scan %s in %s\n", run->scan_id,
          run->options->library_folder);
}

static int32_t write_preview_task(const void* context, ft_text_buffer* buffer,
                                  ft_err* error) {
  (void)error;
  const scan_run* run = context;
  ft_append_text(buffer, "{\"strip\":");
  qx_json_write_string(run->scan_id, buffer);
  ft_append_text(buffer, ",\"kind\":\"preview\",\"name\":");
  qx_json_write_string(PREVIEW_SPOOL_NAME, buffer);
  ft_append_text(buffer, ",\"then\":\"home\"}");
  return 0;
}

static qx_cli_exit post_the_preview(scan_run* run) {
  ft_err error = {""};
  char* body = qx_write_into_new_text(write_preview_task, run, &error);
  if(body == NULL) {
    fprintf(stderr, "qx: out of memory\n");
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_send(run->client, "POST", "/api/tasks", run->session.token,
                       body, &reply, &error);
  free(body);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_json* answer = qx_json_parse(reply.body, reply.body_length, NULL);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  run->task_id = (uint32_t)qx_cli_number_member_or_zero(answer, "id");
  if(reply.status_code != HTTP_ACCEPTED || run->task_id == 0) {
    run->task_id = 0;
    result = qx_cli_say_unexpected_reply("POST /api/tasks", &reply);
  } else if(run->options->is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_NUMBER, NULL, run->task_id, NULL},
      {"kind", QX_CLI_FIELD_TEXT, "preview", 0, NULL}};
    qx_cli_print_json_line("task", fields, sizeof fields / sizeof fields[0]);
  }
  if(result == QX_CLI_EXIT_OK) {
    fprintf(stderr, "qx: preview: task %u\n", (unsigned)run->task_id);
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

static void delete_the_task(scan_run* run) {
  if(run->task_id == 0) return;
  char path[PATH_BYTES];
  snprintf(path, sizeof path, "/api/tasks/%u", (unsigned)run->task_id);
  qx_cli_stop_flag* stop = run->client->stop_or_null;
  run->client->stop_or_null = NULL;
  ft_err error = {""};
  qx_cli_reply reply;
  if(qx_cli_client_request(run->client, "DELETE", path, run->session.token,
                           &reply, &error) == QX_CLI_EXCHANGED) {
    fprintf(stderr, "qx: task %u deleted (%d)\n", (unsigned)run->task_id,
            reply.status_code);
    qx_cli_reply_free(&reply);
  } else {
    fprintf(stderr, "qx: task %u not deleted: %s\n", (unsigned)run->task_id,
            error.message);
  }
  run->client->stop_or_null = stop;
}

static void* read_the_data_socket(void* context) {
  reading_thread* reading = context;
  reading->outcome = qx_cli_data_read_task(&reading->task, &reading->error);
  qx_cli_spool_finish(reading->task.spool);
  return NULL;
}

static int32_t start_reading(scan_run* run, reading_thread* reading,
                             qx_cli_spool* spool, ft_err* error) {
  memset(reading, 0, sizeof *reading);
  reading->client = *run->client;
  memset(&reading->client.connection, 0, sizeof reading->client.connection);
  reading->client.stop_or_null = &reading->is_stop_asked;
  reading->client.on_notice = NULL;
  reading->task.client = &reading->client;
  reading->task.token = run->session.token;
  reading->task.task_id = run->task_id;
  reading->task.spool = spool;
  reading->task.test_stall_before_the_first_image_ack_ms =
    run->options->test_reader_stall_ms;
  if(pthread_create(&reading->thread, NULL, read_the_data_socket, reading) !=
     0) {
    return ft_fail(error, "no thread to read the data socket");
  }
  reading->is_running = true;
  return 0;
}

static void stop_reading(reading_thread* reading) {
  if(reading->is_running == false) return;
  qx_cli_ask_to_stop(&reading->is_stop_asked);
  pthread_join(reading->thread, NULL);
  reading->is_running = false;
}

static void print_frames_found(void* context, const char* sealed_json,
                               size_t length) {
  const scan_run* run = context;
  qx_json* sealed = qx_json_parse(sealed_json, length, NULL);
  const qx_json* frames = qx_json_get(sealed, "frames");
  for(const qx_json* frame = frames != NULL ? frames->first : NULL;
      frame != NULL; frame = frame->next) {
    if(run->options->is_json) {
      qx_cli_json_field data = {"data", QX_CLI_FIELD_JSON, NULL, 0, frame};
      qx_cli_print_json_line("frame", &data, 1);
    } else {
      printf("frame %.0f: %s\n", qx_cli_number_member_or_zero(frame, "n"),
             qx_cli_text_member_or_empty(frame, "type"));
      fflush(stdout);
    }
  }
  qx_json_free(sealed);
}

static void take_spooled_records(scan_run* run, qx_cli_spool_reader* records,
                                 uint64_t committed_bytes,
                                 qx_cli_preview* preview,
                                 engine_outcome* outcome) {
  while(records->read_bytes < committed_bytes && outcome->has_failed == false) {
    qx_cli_record record;
    if(qx_cli_spool_reader_next(records, &record, &outcome->error) != 0) {
      outcome->has_failed = true;
      return;
    }
    if(record.type == QX_CLI_RECORD_IMAGE &&
       preview->is_stream_begun == false &&
       run->options->test_engine_stall_ms > 0) {
      wait_ms(run->options->test_engine_stall_ms);
    }
    if(qx_cli_preview_take(preview, &record, &outcome->error) != 0) {
      outcome->has_failed = true;
    }
  }
  if(outcome->has_failed == false &&
     qx_cli_preview_feed_waiting_lines(preview, &outcome->error) != 0) {
    outcome->has_failed = true;
  }
}

static void run_the_engine(scan_run* run, qx_cli_spool* spool,
                           reading_thread* reading, qx_cli_preview* preview,
                           engine_outcome* outcome) {
  qx_cli_spool_reader records;
  if(qx_cli_spool_reader_open(&records, spool->path, &outcome->error) != 0) {
    outcome->has_failed = true;
    return;
  }
  for(;;) {
    uint64_t committed_bytes = 0;
    qx_cli_spool_wait wait = qx_cli_spool_wait_beyond(
      spool, records.read_bytes, SPOOL_LOOK_EVERY_MS, &committed_bytes);
    if(is_stop_asked(run)) {
      outcome->is_stopped = true;
      break;
    }
    if(wait == QX_CLI_SPOOL_FINISHED) break;
    if(wait == QX_CLI_SPOOL_GREW) {
      take_spooled_records(run, &records, committed_bytes, preview, outcome);
    }
    if(outcome->has_failed || preview->is_ended) break;
  }
  if(outcome->is_stopped || outcome->has_failed) {
    qx_cli_ask_to_stop(&reading->is_stop_asked);
  }
  qx_cli_spool_reader_close(&records);
}

static qx_json* new_json_string_or_null(const char* text) {
  size_t capacity = 2 * strlen(text) + 16;
  char* quoted = malloc(capacity);
  if(quoted == NULL) return NULL;
  ft_text_buffer buffer = {quoted, capacity, 0};
  qx_json_write_string(text, &buffer);
  qx_json* value = qx_json_parse(quoted, buffer.length, NULL);
  free(quoted);
  return value;
}

static int32_t set_holder_decided(scan_run* run, qx_json* scan,
                                  const char* end_text, ft_err* error) {
  qx_json* holder = qx_json_get(scan, "holder");
  const char* choice = qx_cli_text_member_or_empty(holder, "choice");
  if(ftw_holder_decide_end(run->engine, choice, strlen(choice), end_text,
                           strlen(end_text)) != 0) {
    fprintf(stderr, "qx: holder: %s\n", ftw_error(run->engine));
    return 0;
  }
  qx_json* decided = engine_json_or_null(run->engine);
  int32_t result = 0;
  if(qx_json_is_object(decided)) {
    static const char* const KEYS[] = {"type", "code", "note"};
    for(size_t index = 0; index < sizeof KEYS / sizeof KEYS[0]; index++) {
      const qx_json* value = qx_json_get(decided, KEYS[index]);
      qx_json* copy =
        value != NULL ? qx_json_new_copy(value) : qx_json_new_null();
      if(copy == NULL || qx_json_set(holder, KEYS[index], copy) != 0) {
        result = ft_fail(error, "out of memory");
      }
    }
    const char* note = qx_cli_text_member_or_empty(decided, "note");
    if(note[0] != '\0') fprintf(stderr, "qx: holder: %s\n", note);
  }
  qx_json_free(decided);
  return result;
}

static int32_t set_frames_detected(scan_run* run, qx_json* scan,
                                   ft_err* error) {
  if(ftw_job_text(run->engine) != 0) {
    return ft_fail(error, "job: %s", ftw_error(run->engine));
  }
  char* job = engine_text_or_null(run->engine);
  qx_json* detected = job != NULL ? new_json_string_or_null(job) : NULL;
  free(job);
  if(detected == NULL || qx_json_set(scan, "detected", detected) != 0) {
    return ft_fail(error, "out of memory");
  }
  return 0;
}

static int32_t save_what_the_preview_found(scan_run* run,
                                           const qx_cli_preview* preview,
                                           ft_err* error) {
  qx_json* scan = qx_json_parse(run->scan_json, strlen(run->scan_json), error);
  if(scan == NULL) return -1;
  int32_t result = set_holder_decided(run, scan, preview->end_text, error);
  if(result == 0 && preview->frames_found > 0) {
    result = set_frames_detected(run, scan, error);
  }
  char* text = result == 0 ? qx_json_to_text(scan) : NULL;
  qx_json_free(scan);
  if(result != 0) return -1;
  if(text == NULL) return ft_fail(error, "out of memory");
  result = check_scan_record(run, text, error);
  if(result == 0) {
    result = qx_cli_library_write_scan(run->options->library_folder,
                                       run->scan_id, text, error);
  }
  free(run->scan_json);
  run->scan_json = text;
  return result;
}

static void say_preview_done(const scan_run* run,
                             const qx_cli_preview* preview) {
  if(run->options->is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, run->scan_id, 0, NULL},
      {"frames", QX_CLI_FIELD_NUMBER, NULL, preview->frames_found, NULL}};
    qx_cli_print_json_line("preview", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: preview of %s: %u frame%s found\n", run->scan_id,
          (unsigned)preview->frames_found,
          preview->frames_found == 1 ? "" : "s");
}

static qx_cli_exit judge_the_preview(scan_run* run,
                                     const reading_thread* reading,
                                     qx_cli_preview* preview,
                                     engine_outcome* outcome) {
  if(outcome->is_stopped) {
    fprintf(stderr, "qx: stopped\n");
    delete_the_task(run);
    return QX_CLI_EXIT_FAILED;
  }
  if(outcome->has_failed) {
    fprintf(stderr, "qx: preview failed: %s\n", outcome->error.message);
    delete_the_task(run);
    return QX_CLI_EXIT_FAILED;
  }
  if(preview->is_ended == false) {
    fprintf(stderr, "qx: preview failed: %s\n",
            reading->outcome == QX_CLI_DATA_ENDED
              ? "the data ended without the preview's end"
              : reading->error.message);
    delete_the_task(run);
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  if(qx_cli_preview_end(preview, &error) != 0 ||
     save_what_the_preview_found(run, preview, &error) != 0) {
    fprintf(stderr, "qx: preview: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  if(run->options->is_json) {
    char file[SCAN_ID_BYTES + PATH_BYTES];
    snprintf(file, sizeof file, "scans/%s/scan.json", run->scan_id);
    qx_cli_json_field written = {"file", QX_CLI_FIELD_TEXT, file, 0, NULL};
    qx_cli_print_json_line("written", &written, 1);
  }
  say_preview_done(run, preview);
  return QX_CLI_EXIT_OK;
}

static qx_cli_exit stream_the_preview(scan_run* run) {
  ft_err error = {""};
  qx_cli_spool spool;
  if(qx_cli_spool_path(run->scan_id, PREVIEW_SPOOL_NAME, run->boot,
                       run->task_id, run->spool_path, &error) != 0 ||
     qx_cli_spool_create(&spool, run->spool_path, &error) != 0) {
    fprintf(stderr, "qx: spool: %s\n", error.message);
    delete_the_task(run);
    return QX_CLI_EXIT_FAILED;
  }
  reading_thread reading;
  if(start_reading(run, &reading, &spool, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    qx_cli_spool_close(&spool);
    delete_the_task(run);
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_preview preview;
  qx_cli_preview_begin(&preview, run->engine, run->is_slide, print_frames_found,
                       run);
  engine_outcome outcome;
  memset(&outcome, 0, sizeof outcome);
  run_the_engine(run, &spool, &reading, &preview, &outcome);
  if(outcome.is_stopped == false && outcome.has_failed == false) {
    pthread_join(reading.thread, NULL);
    reading.is_running = false;
  }
  stop_reading(&reading);
  qx_cli_exit result = judge_the_preview(run, &reading, &preview, &outcome);
  qx_cli_preview_free(&preview);
  qx_cli_spool_close(&spool);
  if(run->options->is_spool_kept) {
    fprintf(stderr, "qx: spool kept: %s\n", run->spool_path);
  } else {
    remove(run->spool_path);
  }
  return result;
}

static qx_cli_exit preview_in_control(scan_run* run) {
  load_scanner_file(run, "/api/focus.txt", ftw_lens);
  load_scanner_file(run, "/api/dmax.txt", ftw_dmax_load);
  qx_cli_exit result = check_scanner_free(run);
  if(result != QX_CLI_EXIT_OK) return result;
  ft_err error = {""};
  if(make_the_scan(run, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  say_scan_made(run);
  if(is_stop_asked(run)) {
    fprintf(stderr, "qx: stopped\n");
    return QX_CLI_EXIT_FAILED;
  }
  result = post_the_preview(run);
  if(result != QX_CLI_EXIT_OK) return result;
  return stream_the_preview(run);
}

qx_cli_exit qx_cli_scan_preview(qx_cli_client* client,
                                const qx_cli_scan_options* options) {
  scan_run run;
  memset(&run, 0, sizeof run);
  run.client = client;
  run.options = options;
  run.engine = ftw_new();
  if(run.engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_exit result = check_choices(&run);
  if(result == QX_CLI_EXIT_OK) result = read_sancho_version(&run);
  if(result == QX_CLI_EXIT_OK) {
    result = qx_cli_claim_control(client, options->is_take_over, &run.session);
  }
  if(result == QX_CLI_EXIT_OK) {
    ft_err error = {""};
    qx_cli_keeper keeper;
    if(qx_cli_keeper_start(&keeper, client, run.session.token, &error) != 0) {
      fprintf(stderr, "qx: %s\n", error.message);
      result = QX_CLI_EXIT_FAILED;
    } else {
      result = preview_in_control(&run);
      qx_cli_keeper_stop(&keeper);
    }
    qx_cli_release_control(client, &run.session);
  }
  free(run.scan_json);
  ftw_free(run.engine);
  return result;
}
