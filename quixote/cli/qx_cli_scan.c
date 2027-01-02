/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_scan.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ftweb.h"
#include "qx_cli_dark.h"
#include "qx_cli_data.h"
#include "qx_cli_develop.h"
#include "qx_cli_dmax.h"
#include "qx_cli_engine.h"
#include "qx_cli_follow.h"
#include "qx_cli_frames.h"
#include "qx_cli_keeper.h"
#include "qx_cli_library.h"
#include "qx_cli_orient.h"
#include "qx_cli_preview.h"
#include "qx_cli_probe.h"
#include "qx_cli_render.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_spool.h"
#include "qx_cli_tasks.h"
#include "qx_cli_writer.h"
#include "qx_frame_label.h"
#include "qx_text.h"

#define HTTP_OK 200
#define HTTP_ACCEPTED 202
#define HTTP_NOT_FOUND 404
#define AUTOMATIC_HOLDER "auto"
#define PREVIEW_SPOOL_NAME "strip"
#define THEN_HOME "home"
#define THEN_WAIT "wait"
#define VERSION_BYTES 64
#define PATH_BYTES 64
#define DATE_BYTES 48
#define FIRST_YEAR_OF_STRUCT_TM 1900
#define FRAME_LETTER_BYTES 16

typedef struct reading_thread {
  qx_cli_client client;
  qx_cli_data_tasks tasks;
  qx_cli_data_task list[QX_CLI_TASKS_MAX];
  volatile sig_atomic_t is_stop_asked;
  pthread_t thread;
  bool is_running;
} reading_thread;

typedef struct scan_run {
  qx_cli_client* client;
  const qx_cli_scan_options* options;
  ftw* engine;
  qx_cli_session session;
  bool is_slide;
  int32_t first_frame;
  char version[VERSION_BYTES];
  uint32_t boot;
  qx_cli_scan_file scan;
  bool has_scan;
  uint32_t preview_task_id;
  char strip_spool_path[QX_CLI_SPOOL_PATH_BYTES];
  char* meta;
  qx_cli_frames frames;
  qx_cli_posted posted;
  qx_cli_spool spools[QX_CLI_TASKS_MAX];
  uint32_t spools_made;
  bool is_task_over[QX_CLI_TASKS_MAX];
  uint32_t frames_written;
  char* holders_json;
  size_t holders_json_length;
  qx_cli_follow* following;
  int32_t frames_left_for_dust_removal[QX_CLI_RENDER_FRAMES_MAX];
  uint32_t frames_left_for_dust_removal_count;
} scan_run;

typedef struct new_scan_arguments {
  const int32_t* created;
  const char* version;
  const qx_cli_scan_options* options;
  int32_t first_frame;
} new_scan_arguments;

typedef struct name_arguments {
  const char* date;
  const char* names_json;
} name_arguments;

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
  qx_json* holders = qx_cli_engine_json_or_null(run->engine);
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
  qx_json* emulsions = qx_cli_engine_json_or_null(run->engine);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(find_named(emulsions, "id", run->options->emulsion) == NULL) {
    result =
      refuse_choice("emulsion", run->options->emulsion, "", emulsions, "id");
  }
  qx_json_free(emulsions);
  return result;
}

static qx_cli_exit check_frames(const scan_run* run) {
  bool is_all = false;
  int32_t picked[QX_CLI_FRAMES_MAX];
  uint32_t picked_count = 0;
  ft_err error = {""};
  if(qx_cli_frames_parse_choice(run->options->frames_or_null_for_all, &is_all,
                                picked, &picked_count, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_BAD_COMMAND_LINE;
  }
  return QX_CLI_EXIT_OK;
}

static qx_cli_exit check_choices(scan_run* run) {
  qx_cli_exit result = check_emulsion(run);
  if(result == QX_CLI_EXIT_OK) result = check_frames(run);
  if(result != QX_CLI_EXIT_OK) return result;
  if(ftw_resolutions(run->engine, &run->options->ppi, 1, NULL, 0) != 0) {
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

static qx_cli_exit load_the_scan_servers_holders(scan_run* run) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange = qx_cli_client_request(
    run->client, "GET", "/api/holders", "", &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code == HTTP_NOT_FOUND) {
    fprintf(stderr, "qx: the scan server is older than this qx: update it\n");
    result = QX_CLI_EXIT_FAILED;
  } else if(reply.status_code != HTTP_OK) {
    result = qx_cli_say_unexpected_reply("GET /api/holders", &reply);
  } else if(ftw_holders_load(run->engine, reply.body, reply.body_length) < 0) {
    fprintf(stderr, "qx: %s\n", ftw_error(run->engine));
    result = QX_CLI_EXIT_FAILED;
  } else {
    run->holders_json = reply.body;
    run->holders_json_length = reply.body_length;
    reply.body = NULL;
  }
  qx_cli_reply_free(&reply);
  return result;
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

static void read_local_date(int32_t created[QX_CLI_ENGINE_CLOCK_PARTS],
                            char date[DATE_BYTES]) {
  qx_cli_engine_local_clock(created);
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
  for(int32_t part = 0; part < QX_CLI_ENGINE_CLOCK_PARTS; part++) {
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
  ft_append_format(buffer, ",\"first_frame\":%d}", (int)arguments->first_frame);
  return 0;
}

static int32_t name_the_scan(scan_run* run, const char* date,
                             qx_cli_place* place, ft_err* error) {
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
  qx_json* name = qx_cli_engine_json_or_null(run->engine);
  int32_t result = 0;
  if(name == NULL || name->type != QX_JSON_STRING) {
    result = ft_fail(error, "scan name: not a name");
  } else {
    result = qx_cli_library_place_in_a_new_folder(
      run->engine, run->options->library_folder, name->string, place, error);
  }
  qx_json_free(name);
  return result;
}

static int32_t check_new_scan(scan_run* run, const char* folder,
                              const char* text, ft_err* error) {
  if(ftw_scan_check(run->engine, text, strlen(text)) != 0) {
    return ft_fail(error, "scan %s: %s", folder, ftw_error(run->engine));
  }
  if(ftw_out_len(run->engine) > 0) {
    return ft_fail(error, "scan %s: not written: %.*s", folder,
                   (int)ftw_out_len(run->engine),
                   (const char*)ftw_out(run->engine));
  }
  return 0;
}

static int32_t make_the_scan(scan_run* run, ft_err* error) {
  int32_t created[QX_CLI_ENGINE_CLOCK_PARTS];
  char date[DATE_BYTES];
  qx_cli_place place;
  read_local_date(created, date);
  if(name_the_scan(run, date, &place, error) != 0) return -1;
  if(qx_cli_library_first_frame(run->engine, run->options->library_folder,
                                &place, NULL, &run->first_frame, error) != 0) {
    return -1;
  }
  new_scan_arguments arguments = {created, run->version, run->options,
                                  run->first_frame};
  char* text =
    qx_write_into_new_text(write_new_scan_arguments, &arguments, error);
  if(text == NULL) return -1;
  int engine_result = ftw_scan_new(run->engine, text, strlen(text));
  free(text);
  if(engine_result != 0) {
    return ft_fail(error, "scan record: %s", ftw_error(run->engine));
  }
  char* scan_json = qx_cli_engine_text_or_null(run->engine);
  if(scan_json == NULL) return ft_fail(error, "out of memory");
  int32_t result = check_new_scan(run, place.folder, scan_json, error);
  if(result == 0) {
    result = qx_cli_library_add_scan(run->options->library_folder, &place,
                                     scan_json, error);
  }
  if(result == 0) {
    result = qx_cli_scan_file_take(&run->scan, run->engine,
                                   run->options->library_folder, &place,
                                   scan_json, error);
    run->has_scan = result == 0;
  }
  free(scan_json);
  return result == 0
           ? qx_cli_develop_read_film(&run->scan, &run->is_slide, error)
           : -1;
}

static const char* strip_of(const scan_run* run) { return run->scan.place.id; }

static const char* folder_of(const scan_run* run) {
  return run->scan.place.folder;
}

static void say_scan_made(const scan_run* run) {
  if(run->options->is_json) {
    qx_cli_json_field id = {"id", QX_CLI_FIELD_TEXT, folder_of(run), 0, NULL};
    qx_cli_print_json_line("scan", &id, 1);
  }
  fprintf(stderr, "qx: scan %s in %s\n", folder_of(run),
          run->options->library_folder);
}

static int32_t write_preview_task(const void* context, ft_text_buffer* buffer,
                                  ft_err* error) {
  (void)error;
  const scan_run* run = context;
  ft_append_text(buffer, "{\"strip\":");
  qx_json_write_string(strip_of(run), buffer);
  ft_append_text(buffer, ",\"kind\":\"preview\",\"name\":");
  qx_json_write_string(PREVIEW_SPOOL_NAME, buffer);
  ft_append_text(buffer, ",\"then\":");
  qx_json_write_string(run->options->is_preview_only ? THEN_HOME : THEN_WAIT,
                       buffer);
  ft_append_text(buffer, ",\"holder\":");
  qx_json_write_string(run->options->holder, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

static qx_cli_exit post_the_preview(scan_run* run) {
  ft_err error = {""};
  if(qx_cli_tasks_redo(run->client, run->session.token, run->engine,
                       strip_of(run), PREVIEW_SPOOL_NAME, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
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
  run->preview_task_id = (uint32_t)qx_cli_number_member_or_zero(answer, "id");
  if(reply.status_code != HTTP_ACCEPTED || run->preview_task_id == 0) {
    run->preview_task_id = 0;
    result = qx_cli_say_unexpected_reply("POST /api/tasks", &reply);
  } else if(run->options->is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_NUMBER, NULL, run->preview_task_id, NULL},
      {"kind", QX_CLI_FIELD_TEXT, "preview", 0, NULL}};
    qx_cli_print_json_line("task", fields, sizeof fields / sizeof fields[0]);
  }
  if(result == QX_CLI_EXIT_OK) {
    fprintf(stderr, "qx: preview: task %u\n", (unsigned)run->preview_task_id);
  }
  qx_json_free(answer);
  qx_cli_reply_free(&reply);
  return result;
}

static void delete_task(scan_run* run, uint32_t task_id) {
  if(task_id == 0) return;
  char path[PATH_BYTES];
  snprintf(path, sizeof path, "/api/tasks/%u", (unsigned)task_id);
  qx_cli_stop_flag* stop = run->client->stop_or_null;
  run->client->stop_or_null = NULL;
  ft_err error = {""};
  qx_cli_reply reply;
  if(qx_cli_client_request(run->client, "DELETE", path, run->session.token,
                           &reply, &error) == QX_CLI_EXCHANGED) {
    fprintf(stderr, "qx: task %u deleted (%d)\n", (unsigned)task_id,
            reply.status_code);
    qx_cli_reply_free(&reply);
  } else {
    fprintf(stderr, "qx: task %u not deleted: %s\n", (unsigned)task_id,
            error.message);
  }
  run->client->stop_or_null = stop;
}

static void* read_the_data_socket(void* context) {
  reading_thread* reading = context;
  qx_cli_data_read_tasks(&reading->tasks);
  return NULL;
}

static int32_t start_reading(scan_run* run, reading_thread* reading,
                             ft_err* error) {
  memset(reading, 0, sizeof *reading);
  reading->client = *run->client;
  memset(&reading->client.connection, 0, sizeof reading->client.connection);
  reading->client.stop_or_null = &reading->is_stop_asked;
  reading->client.on_notice = NULL;
  qx_cli_data_tasks_begin(&reading->tasks, &reading->client, run->session.token,
                          reading->list, QX_CLI_TASKS_MAX);
  bool is_the_last_stream =
    run->options->is_preview_only || run->posted.count > 0;
  reading->tasks.test_stall_before_the_first_image_ack_ms =
    is_the_last_stream ? run->options->test_reader_stall_ms : 0;
  if(pthread_create(&reading->thread, NULL, read_the_data_socket, reading) !=
     0) {
    qx_cli_data_tasks_end(&reading->tasks);
    return ft_fail(error, "no thread to read the data socket");
  }
  reading->is_running = true;
  return 0;
}

static void stop_reading(reading_thread* reading, bool is_asked) {
  if(reading->is_running == false) return;
  qx_cli_data_tasks_close(&reading->tasks);
  if(is_asked) qx_cli_ask_to_stop(&reading->is_stop_asked);
  pthread_join(reading->thread, NULL);
  qx_cli_data_tasks_end(&reading->tasks);
  reading->is_running = false;
}

static void print_frames_found(void* context, const char* sealed_json,
                               size_t length) {
  const scan_run* run = context;
  qx_json* sealed = qx_json_parse(sealed_json, length, NULL);
  const qx_json* frames = qx_json_get(sealed, "frames");
  for(const qx_json* frame = frames != NULL ? frames->first : NULL;
      frame != NULL; frame = frame->next) {
    char letter[FRAME_LETTER_BYTES] = "";
    ft_text_buffer text = {letter, sizeof letter, 0};
    qx_frame_label_write_letter_of_n(
      run->scan.scan, (int32_t)qx_cli_number_member_or_zero(frame, "n"), &text);
    if(run->options->is_json) {
      qx_cli_json_field fields[] = {
        {"letter", QX_CLI_FIELD_TEXT, letter, 0, NULL},
        {"data", QX_CLI_FIELD_JSON, NULL, 0, frame}};
      qx_cli_print_json_line("frame", fields, sizeof fields / sizeof fields[0]);
    } else {
      printf("frame %s: %s\n", letter,
             qx_cli_text_member_or_empty(frame, "type"));
      fflush(stdout);
    }
  }
  qx_json_free(sealed);
}

static int32_t set_holder_decided(scan_run* run, const char* end_text,
                                  ft_err* error) {
  qx_json* holder = qx_json_get(run->scan.scan, "holder");
  const char* choice = qx_cli_text_member_or_empty(holder, "choice");
  if(ftw_holder_decide_end(run->engine, choice, strlen(choice), end_text,
                           strlen(end_text)) != 0) {
    fprintf(stderr, "qx: holder: %s\n", ftw_error(run->engine));
    return 0;
  }
  qx_json* decided = qx_cli_engine_json_or_null(run->engine);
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

static int32_t set_frames_detected(scan_run* run, ft_err* error) {
  if(ftw_job_text(run->engine) != 0) {
    return ft_fail(error, "job: %s", ftw_error(run->engine));
  }
  char* job = qx_cli_engine_text_or_null(run->engine);
  if(job == NULL) return ft_fail(error, "out of memory");
  int32_t result =
    qx_cli_scan_file_set_text(&run->scan, "detected", job, error);
  free(job);
  return result;
}

static int32_t save_what_the_preview_found(scan_run* run,
                                           const qx_cli_preview* preview,
                                           ft_err* error) {
  int32_t result =
    set_holder_decided(run, qx_cli_preview_end_text(preview), error);
  if(result == 0 && preview->frames_found > 0) {
    result = set_frames_detected(run, error);
  }
  if(result == 0) result = qx_cli_scan_file_save(&run->scan, error);
  return result;
}

static int32_t turn_the_new_frames_right_side_up(scan_run* run,
                                                 const qx_cli_preview* preview,
                                                 ft_err* error) {
  if(preview->frames_found == 0) return 0;
  char* scan_json = qx_cli_scan_file_text(&run->scan);
  if(scan_json == NULL) return ft_fail(error, "out of memory");
  char* change = NULL;
  qx_cli_orient_preview_of_a_new_scan(
    run->engine, scan_json, preview->header != NULL ? preview->header : "",
    &change);
  free(scan_json);
  int32_t result = change != NULL
                     ? qx_cli_scan_file_change(
                         &run->scan, qx_cli_engine_write_text, change, error)
                     : 0;
  free(change);
  return result;
}

static void say_preview_done(const scan_run* run,
                             const qx_cli_preview* preview) {
  if(run->options->is_json) {
    qx_cli_develop_tell_written(true, folder_of(run), run->scan.place.record);
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, folder_of(run), 0, NULL},
      {"frames", QX_CLI_FIELD_NUMBER, NULL, preview->frames_found, NULL}};
    qx_cli_print_json_line("preview", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: preview of %s: %u frame%s found\n", folder_of(run),
          (unsigned)preview->frames_found,
          preview->frames_found == 1 ? "" : "s");
}

static qx_cli_exit judge_the_preview(scan_run* run,
                                     const reading_thread* reading,
                                     qx_cli_preview* preview,
                                     qx_cli_replay_outcome outcome,
                                     const ft_err* replay_error) {
  const char* why = NULL;
  switch(outcome) {
    case QX_CLI_REPLAY_DONE:
      break;
    case QX_CLI_REPLAY_STOPPED:
      why = "stopped";
      break;
    case QX_CLI_REPLAY_FAILED:
      why = replay_error->message;
      break;
    case QX_CLI_REPLAY_RAN_OUT:
      why = reading->list[0].error.message[0] != '\0'
              ? reading->list[0].error.message
              : "the data ended without the preview's end";
      break;
  }
  if(why != NULL) {
    fprintf(stderr, "qx: preview failed: %s\n", why);
    delete_task(run, run->preview_task_id);
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  if(qx_cli_preview_end(preview, &error) != 0 ||
     turn_the_new_frames_right_side_up(run, preview, &error) != 0 ||
     save_what_the_preview_found(run, preview, &error) != 0) {
    fprintf(stderr, "qx: preview: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  free(run->meta);
  run->meta = strdup(preview->header != NULL ? preview->header : "");
  if(run->meta == NULL) {
    fprintf(stderr, "qx: out of memory\n");
    return QX_CLI_EXIT_FAILED;
  }
  say_preview_done(run, preview);
  return QX_CLI_EXIT_OK;
}

static void load_the_scanners_files_then_measure_dmax(void* context,
                                                      const qx_cli_parts* parts,
                                                      const qx_cli_part* part) {
  scan_run* run = context;
  load_scanner_file(run, "/api/focus.txt", ftw_lens);
  load_scanner_file(run, "/api/dmax.txt", ftw_dmax_load);
  qx_cli_dmax_measure_fresh(run->client, run->session.token, run->engine, parts,
                            part, strip_of(run));
}

static qx_cli_exit stream_the_preview(scan_run* run) {
  ft_err error = {""};
  qx_cli_spool spool;
  if(qx_cli_spool_path(strip_of(run), PREVIEW_SPOOL_NAME, run->boot,
                       run->preview_task_id, run->strip_spool_path,
                       &error) != 0 ||
     qx_cli_spool_create(&spool, run->strip_spool_path, &error) != 0 ||
     qx_cli_develop_keep_holders(run->strip_spool_path, run->holders_json,
                                 run->holders_json_length, &error) != 0) {
    fprintf(stderr, "qx: spool: %s\n", error.message);
    delete_task(run, run->preview_task_id);
    return QX_CLI_EXIT_FAILED;
  }
  reading_thread* reading = malloc(sizeof *reading);
  int32_t started = reading != NULL ? start_reading(run, reading, &error)
                                    : ft_fail(&error, "out of memory");
  if(started == 0 &&
     qx_cli_data_tasks_add(&reading->tasks, run->preview_task_id, &spool,
                           &error) != 0) {
    stop_reading(reading, true);
    started = -1;
  }
  if(started != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    free(reading);
    qx_cli_spool_close(&spool);
    delete_task(run, run->preview_task_id);
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_preview preview;
  qx_cli_data_tasks_close(&reading->tasks);
  qx_cli_preview_begin(&preview, run->engine, run->is_slide, run->first_frame,
                       print_frames_found, run);
  qx_cli_parts_check_dark_lines_of_new_scan(&preview.parts, run->boot,
                                            run->preview_task_id);
  qx_cli_preview_set_holder(&preview, run->options->holder);
  qx_cli_preview_on_first_image(&preview,
                                load_the_scanners_files_then_measure_dmax, run);
  preview.test_stall_before_the_image_ms = run->options->test_engine_stall_ms;
  qx_cli_replay_outcome outcome = qx_cli_preview_replay(
    &preview, &spool, run->strip_spool_path, run->options->stop, &error);
  stop_reading(reading, outcome == QX_CLI_REPLAY_STOPPED ||
                          outcome == QX_CLI_REPLAY_FAILED);
  qx_cli_exit result =
    judge_the_preview(run, reading, &preview, outcome, &error);
  free(reading);
  qx_cli_preview_free(&preview);
  qx_cli_spool_close(&spool);
  return result;
}

static void writer_says(void* context, int32_t frame, const char* text,
                        bool is_bad) {
  const scan_run* run = context;
  qx_cli_develop_tell(run->options->is_json, frame, text, is_bad);
}

static void writer_wrote(void* context, const char* scan_folder,
                         const char* inside_the_scan) {
  const scan_run* run = context;
  qx_cli_develop_tell_written(run->options->is_json, scan_folder,
                              inside_the_scan);
}

static void writer_stops_task(void* context, uint32_t task_id) {
  scan_run* run = context;
  for(uint32_t index = 0; index < run->posted.count; index++) {
    if(run->posted.tasks[index].id != task_id) continue;
    if(run->is_task_over[index]) return;
    run->is_task_over[index] = true;
  }
  delete_task(run, task_id);
}

static bool writer_asks_stop(void* context) { return is_stop_asked(context); }

static void writer_saw_record(void* context, const qx_cli_record* record) {
  scan_run* run = context;
  if(run->following != NULL) qx_cli_follow_take(run->following, record);
}

static void write_one_window(scan_run* run, uint32_t index,
                             const reading_thread* reading) {
  const qx_cli_posted_task* posted = &run->posted.tasks[index];
  qx_cli_writer_task task;
  memset(&task, 0, sizeof task);
  task.name = posted->name;
  task.id = posted->id;
  task.boot = run->boot;
  memcpy(task.frames, posted->frames, sizeof task.frames);
  task.frame_count = posted->frame_count;
  task.keys = posted->keys;
  qx_cli_writer_hooks hooks = {run,
                               writer_says,
                               writer_wrote,
                               writer_stops_task,
                               writer_asks_stop,
                               writer_saw_record};
  qx_cli_writer* writer = malloc(sizeof *writer);
  qx_cli_follow* follow = malloc(sizeof *follow);
  if(writer == NULL || follow == NULL) {
    fprintf(stderr, "qx: %s: out of memory\n", posted->name);
    free(writer);
    free(follow);
    return;
  }
  qx_cli_follow_facts facts = {run->engine, run->client, run->session.token,
                               &run->scan, posted};
  qx_cli_follow_begin(follow, &facts);
  run->following = follow;
  qx_cli_writer_begin(writer, run->engine, &run->scan, &task, &hooks);
  qx_cli_parts_check_dark_lines_of_new_scan(&writer->parts, run->boot,
                                            posted->id);
  qx_cli_spool* spool = &run->spools[index];
  qx_cli_writer_write_spool(writer, spool, spool->path, run->options->stop,
                            &reading->list[index].error);
  run->following = NULL;
  qx_cli_follow_free(follow);
  free(follow);
  int32_t done[QX_CLI_WRITER_FRAMES_MAX];
  run->frames_written += qx_cli_writer_frames_done(writer, done);
  uint32_t left = qx_cli_writer_frames_left_for_dust_removal(writer, done);
  for(uint32_t at = 0; at < left && run->frames_left_for_dust_removal_count <
                                      QX_CLI_RENDER_FRAMES_MAX;
      at++) {
    run->frames_left_for_dust_removal
      [run->frames_left_for_dust_removal_count++] = done[at];
  }
  bool is_whole = qx_cli_writer_is_whole(writer);
  qx_cli_writer_free(writer);
  free(writer);
  qx_cli_develop_remove_spool(spool->path, run->options->is_spool_kept,
                              is_whole);
}

static int32_t read_new_tasks(scan_run* run, reading_thread* reading,
                              ft_err* error) {
  for(uint32_t index = run->spools_made; index < run->posted.count; index++) {
    const qx_cli_posted_task* task = &run->posted.tasks[index];
    char path[QX_CLI_SPOOL_PATH_BYTES];
    if(qx_cli_spool_path(strip_of(run), task->name, run->boot, task->id, path,
                         error) != 0 ||
       qx_cli_spool_create(&run->spools[index], path, error) != 0) {
      return -1;
    }
    run->spools_made++;
    if(qx_cli_data_tasks_add(&reading->tasks, task->id, &run->spools[index],
                             error) != 0) {
      return -1;
    }
  }
  if(run->posted.is_probing == false) qx_cli_data_tasks_close(&reading->tasks);
  return 0;
}

static void delete_the_tasks_left(scan_run* run) {
  for(uint32_t index = 0; index < run->posted.count; index++) {
    if(run->is_task_over[index]) continue;
    run->is_task_over[index] = true;
    delete_task(run, run->posted.tasks[index].id);
  }
}

static qx_cli_exit fail_with(const ft_err* error) {
  fprintf(stderr, "qx: %s\n", error->message);
  return QX_CLI_EXIT_FAILED;
}

typedef enum probe_turn {
  PROBE_TURN_WRITE,
  PROBE_TURN_SKIP,
  PROBE_TURN_STOP
} probe_turn;

static probe_turn answer_the_probe(scan_run* run, uint32_t index,
                                   reading_thread* reading,
                                   const qx_cli_tasks_poster* poster) {
  qx_cli_posted_task* task = &run->posted.tasks[index];
  qx_cli_probe_facts facts = {
    run->engine, run->client,         run->session.token, &run->scan,
    task,        &run->spools[index], run->options->stop};
  qx_cli_probe_outcome outcome = qx_cli_probe_answer(&facts);
  run->posted.is_probing = false;
  ft_err error = {""};
  probe_turn turn = PROBE_TURN_WRITE;
  if(outcome == QX_CLI_PROBE_STOPPED) {
    turn = PROBE_TURN_STOP;
  } else if(outcome == QX_CLI_PROBE_DROPPED) {
    run->is_task_over[index] = true;
    qx_cli_develop_remove_spool(run->spools[index].path,
                                run->options->is_spool_kept, true);
    turn = PROBE_TURN_SKIP;
  } else if(qx_cli_tasks_post(poster, &run->posted, &error) != 0) {
    fail_with(&error);
  }
  if(read_new_tasks(run, reading, &error) != 0) {
    fail_with(&error);
    turn = PROBE_TURN_STOP;
  }
  return turn;
}

static void write_each_window(scan_run* run, reading_thread* reading,
                              const qx_cli_tasks_poster* poster) {
  for(uint32_t index = 0; index < run->posted.count; index++) {
    if(is_stop_asked(run)) break;
    probe_turn turn = PROBE_TURN_WRITE;
    if(run->posted.tasks[index].is_probe) {
      turn = answer_the_probe(run, index, reading, poster);
    }
    if(turn == PROBE_TURN_STOP) break;
    if(turn == PROBE_TURN_WRITE) write_one_window(run, index, reading);
  }
}

static qx_cli_exit write_the_windows(scan_run* run,
                                     const qx_cli_tasks_poster* poster) {
  ft_err error = {""};
  reading_thread* reading = malloc(sizeof *reading);
  int32_t result = reading != NULL ? start_reading(run, reading, &error)
                                   : ft_fail(&error, "out of memory");
  if(result == 0) result = read_new_tasks(run, reading, &error);
  if(result != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
  } else {
    write_each_window(run, reading, poster);
  }
  if(reading != NULL) {
    stop_reading(reading, true);
    uint32_t read_count = run->spools_made;
    for(uint32_t index = 0; result == 0 && index < read_count; index++) {
      if(reading->list[index].outcome == QX_CLI_DATA_ENDED) {
        run->is_task_over[index] = true;
      }
    }
  }
  if(is_stop_asked(run)) fprintf(stderr, "qx: stopped\n");
  delete_the_tasks_left(run);
  for(uint32_t index = 0; index < run->spools_made; index++) {
    qx_cli_spool_close(&run->spools[index]);
  }
  free(reading);
  return result == 0 ? QX_CLI_EXIT_OK : QX_CLI_EXIT_FAILED;
}

static qx_cli_exit post_and_write(scan_run* run) {
  ft_err error = {""};
  qx_cli_frames_choice choice = {run->options->frames_or_null_for_all,
                                 run->options->job_file_or_null,
                                 run->options->is_fastest,
                                 run->options->is_probe_on,
                                 run->options->is_dust_removed,
                                 run->options->ppi};
  if(qx_cli_frames_set_up(run->engine, &run->scan, run->meta, &choice,
                          &run->frames, &error) != 0) {
    return fail_with(&error);
  }
  qx_cli_tasks_poster poster = {
    run->client,  run->session.token, run->engine,          &run->scan,
    &run->frames, run->meta,          run->options->is_json};
  if(qx_cli_tasks_load_strip_focus(&poster, &error) != 0) {
    return fail_with(&error);
  }
  int32_t posted = qx_cli_tasks_post(&poster, &run->posted, &error);
  if(posted != 0 || is_stop_asked(run)) {
    if(posted != 0) fail_with(&error);
    if(is_stop_asked(run)) fprintf(stderr, "qx: stopped\n");
    delete_the_tasks_left(run);
    return QX_CLI_EXIT_FAILED;
  }
  return write_the_windows(run, &poster);
}

static void say_scan_done(const scan_run* run) {
  uint32_t chosen = run->frames.chosen_count;
  if(run->options->is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, folder_of(run), 0, NULL},
      {"frames", QX_CLI_FIELD_NUMBER, NULL, chosen, NULL},
      {"written", QX_CLI_FIELD_NUMBER, NULL, run->frames_written, NULL}};
    qx_cli_print_json_line("done", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: %s: %u of %u frame%s written\n", folder_of(run),
          (unsigned)run->frames_written, (unsigned)chosen,
          chosen == 1 ? "" : "s");
}

static qx_cli_exit render_the_frames_left_for_dust_removal(scan_run* run) {
  if(run->frames_left_for_dust_removal_count == 0) return QX_CLI_EXIT_OK;
  return qx_cli_render_frames(
    run->engine, run->options->library_folder, &run->scan.place,
    run->frames_left_for_dust_removal, run->frames_left_for_dust_removal_count,
    run->options->is_json);
}

static qx_cli_exit scan_in_control(scan_run* run) {
  qx_cli_exit result = check_scanner_free(run);
  if(result != QX_CLI_EXIT_OK) return result;
  ft_err error = {""};
  if(make_the_scan(run, &error) != 0) return fail_with(&error);
  say_scan_made(run);
  if(is_stop_asked(run)) {
    fprintf(stderr, "qx: stopped\n");
    return QX_CLI_EXIT_FAILED;
  }
  result = post_the_preview(run);
  if(result == QX_CLI_EXIT_OK) result = stream_the_preview(run);
  if(result == QX_CLI_EXIT_OK && run->options->is_preview_only == false) {
    result = post_and_write(run);
    if(result == QX_CLI_EXIT_OK) say_scan_done(run);
    if(run->frames_written < run->frames.chosen_count) {
      result = QX_CLI_EXIT_FAILED;
    }
    if(render_the_frames_left_for_dust_removal(run) != QX_CLI_EXIT_OK) {
      result = QX_CLI_EXIT_FAILED;
    }
  }
  if(run->strip_spool_path[0] != '\0') {
    qx_cli_develop_remove_spool(run->strip_spool_path,
                                run->options->is_spool_kept,
                                result == QX_CLI_EXIT_OK);
  }
  return result;
}

qx_cli_exit qx_cli_scan(qx_cli_client* client,
                        const qx_cli_scan_options* options) {
  scan_run* run = calloc(1, sizeof *run);
  if(run == NULL) {
    fprintf(stderr, "qx: out of memory\n");
    return QX_CLI_EXIT_FAILED;
  }
  run->client = client;
  run->options = options;
  run->engine = ftw_new();
  if(run->engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    free(run);
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_exit result = check_choices(run);
  if(result == QX_CLI_EXIT_OK) result = read_sancho_version(run);
  if(result == QX_CLI_EXIT_OK) result = load_the_scan_servers_holders(run);
  if(result == QX_CLI_EXIT_OK) result = check_holder(run);
  if(result == QX_CLI_EXIT_OK) {
    result = qx_cli_claim_control(client, options->is_take_over, &run->session);
  }
  if(result == QX_CLI_EXIT_OK) {
    ft_err error = {""};
    qx_cli_keeper keeper;
    if(qx_cli_keeper_start(&keeper, client, run->session.token, &error) != 0) {
      result = fail_with(&error);
    } else {
      result = scan_in_control(run);
      qx_cli_dark_store_what_the_scans_showed(client, run->session.token,
                                              run->engine);
      qx_cli_keeper_stop(&keeper);
    }
    qx_cli_release_control(client, &run->session);
  }
  qx_cli_tasks_free(&run->posted);
  if(run->has_scan) qx_cli_scan_file_free(&run->scan);
  free(run->meta);
  free(run->holders_json);
  ftw_free(run->engine);
  free(run);
  return result;
}
