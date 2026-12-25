/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_window.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ftweb.h"
#include "qx_cli_dark.h"
#include "qx_cli_data.h"
#include "qx_cli_develop.h"
#include "qx_cli_engine.h"
#include "qx_cli_keeper.h"
#include "qx_cli_part.h"
#include "qx_cli_replay.h"
#include "qx_cli_session.h"
#include "qx_cli_spool.h"
#include "qx_cli_tasks.h"
#include "qx_json.h"
#include "qx_text.h"

#define HTTP_OK 200
#define HTTP_ACCEPTED 202
#define HTTP_UNSAFE_OR_BAD_BODY 422
#define STRIP_LABEL_OF_A_RAW_WINDOW "window"
#define BIN_THE_SCAN_SERVER_PICKS_FOR_THE_PPI 0
#define FOCUS_OFFSET_AT_THE_LENS_TABLES_FOCUS 0
#define FRAME_NUMBER_OF_THE_WHOLE_WINDOW 0
#define WINDOW_NUMBERS 4
#define NAME_BYTES 64
#define DNG_PATH_BYTES (NAME_BYTES + sizeof ".dng")
#define PATH_BYTES 64
#define DNG_FILE_MODE 0644
#define TASKS_ONE_WINDOW_READS 1

typedef struct reading_thread {
  qx_cli_client client;
  qx_cli_data_tasks tasks;
  qx_cli_data_task list[TASKS_ONE_WINDOW_READS];
  volatile sig_atomic_t is_stop_asked;
  pthread_t thread;
  bool is_running;
} reading_thread;

typedef struct window_run {
  qx_cli_client* client;
  const qx_cli_window_options* options;
  ftw* engine;
  qx_cli_session session;
  uint32_t boot;
  char name[NAME_BYTES];
  uint32_t task_id;
  bool is_task_over;
  char spool_path[QX_CLI_SPOOL_PATH_BYTES];
} window_run;

typedef struct dng_sink {
  ftw* engine;
  const char* name;
  qx_cli_parts parts;
  int32_t handle;
  FILE* file;
  uint64_t bytes;
  bool is_written;
  char path[DNG_PATH_BYTES];
} dng_sink;

static const char* read_whole_number_up_to(const char* text, char ending,
                                           int32_t* number) {
  char* end = NULL;
  errno = 0;
  long long value = strtoll(text, &end, 10);
  bool is_whole_number = end != text &&
                         *end == ending &&
                         errno == 0 &&
                         value >= INT32_MIN &&
                         value <= INT32_MAX;
  if(is_whole_number == false) return NULL;
  *number = (int32_t)value;
  return *end == '\0' ? end : end + 1;
}

int32_t qx_cli_window_read(const char* window_text, const char* ppi_text,
                           const char* bin_text_or_null,
                           qx_cli_window_options* options, ft_err* error) {
  int32_t* numbers[WINDOW_NUMBERS] = {&options->x_um, &options->y_um,
                                      &options->w_um, &options->h_um};
  const char* at = window_text;
  for(uint32_t index = 0; index < WINDOW_NUMBERS && at != NULL; index++) {
    char ending = index + 1 < WINDOW_NUMBERS ? ',' : '\0';
    at = read_whole_number_up_to(at, ending, numbers[index]);
  }
  if(at == NULL) {
    return ft_fail(error, "--window x,y,w,h: four whole numbers, in um");
  }
  if(ppi_text == NULL ||
     read_whole_number_up_to(ppi_text, '\0', &options->ppi) == NULL) {
    return ft_fail(error, "--window needs --ppi, a whole number");
  }
  options->bin = BIN_THE_SCAN_SERVER_PICKS_FOR_THE_PPI;
  if(bin_text_or_null != NULL &&
     read_whole_number_up_to(bin_text_or_null, '\0', &options->bin) == NULL) {
    return ft_fail(error, "--bin: a whole number");
  }
  return 0;
}

static qx_cli_exit fail_with(const ft_err* error) {
  fprintf(stderr, "qx: %s\n", error->message);
  return QX_CLI_EXIT_FAILED;
}

static qx_cli_exit read_boot(window_run* run) {
  ft_err error = {""};
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_request(run->client, "GET", "/api/tasks", "", &reply, &error);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_json* queue = qx_json_parse(reply.body, reply.body_length, NULL);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply.status_code != HTTP_OK || qx_json_is_object(queue) == false) {
    result = qx_cli_say_unexpected_reply("GET /api/tasks", &reply);
  }
  run->boot = (uint32_t)qx_cli_number_member_or_zero(queue, "boot");
  qx_json_free(queue);
  qx_cli_reply_free(&reply);
  return result;
}

static void name_the_window(window_run* run) {
  int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS];
  qx_cli_engine_local_clock(clock);
  snprintf(run->name, sizeof run->name, "window-%04d%02d%02d-%02d%02d%02d",
           (int)clock[0], (int)clock[1], (int)clock[2], (int)clock[3],
           (int)clock[4], (int)clock[5]);
}

static int32_t write_window_task(const void* context, ft_text_buffer* out,
                                 ft_err* error) {
  (void)error;
  const window_run* run = context;
  const qx_cli_window_options* options = run->options;
  ft_append_text(out, "{\"strip\":");
  qx_json_write_string(STRIP_LABEL_OF_A_RAW_WINDOW, out);
  ft_append_text(out, ",\"kind\":\"scan\",\"name\":");
  qx_json_write_string(run->name, out);
  ft_append_format(out,
                   ",\"window\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                   "\"ppi\":%d,\"bin\":%d}",
                   (int)options->x_um, (int)options->y_um, (int)options->w_um,
                   (int)options->h_um, (int)options->ppi, (int)options->bin);
  ft_append_format(out, ",\"focus\":{\"offset\":%d},\"then\":\"home\"",
                   FOCUS_OFFSET_AT_THE_LENS_TABLES_FOCUS);
  ft_append_text(out, ",\"holder\":");
  qx_json_write_string(options->holder, out);
  ft_append_text(out, "}");
  return 0;
}

static void say_task_posted(const window_run* run) {
  if(run->options->is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_NUMBER, NULL, run->task_id, NULL},
      {"kind", QX_CLI_FIELD_TEXT, "window", 0, NULL},
      {"name", QX_CLI_FIELD_TEXT, run->name, 0, NULL}};
    qx_cli_print_json_line("task", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: window %s: task %u\n", run->name,
          (unsigned)run->task_id);
}

static qx_cli_exit judge_the_post(window_run* run, const qx_cli_reply* reply) {
  qx_json* answer = qx_json_parse(reply->body, reply->body_length, NULL);
  run->task_id = (uint32_t)qx_cli_number_member_or_zero(answer, "id");
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(reply->status_code == HTTP_UNSAFE_OR_BAD_BODY) {
    fprintf(stderr, "qx: the scan server refused the window: %s\n",
            qx_cli_text_member_or_empty(answer, "error"));
    result = QX_CLI_EXIT_FAILED;
  } else if(reply->status_code != HTTP_ACCEPTED || run->task_id == 0) {
    result = qx_cli_say_unexpected_reply("POST /api/tasks", reply);
  }
  if(result != QX_CLI_EXIT_OK) run->task_id = 0;
  qx_json_free(answer);
  return result;
}

static qx_cli_exit post_the_window(window_run* run) {
  ft_err error = {""};
  if(qx_cli_tasks_redo(run->client, run->session.token, run->engine,
                       STRIP_LABEL_OF_A_RAW_WINDOW, run->name, &error) != 0) {
    return fail_with(&error);
  }
  char* body = qx_write_into_new_text(write_window_task, run, &error);
  if(body == NULL) return fail_with(&error);
  qx_cli_reply reply;
  qx_cli_exchange exchange =
    qx_cli_client_send(run->client, "POST", "/api/tasks", run->session.token,
                       body, &reply, &error);
  free(body);
  if(exchange != QX_CLI_EXCHANGED) {
    return qx_cli_exit_for_exchange(exchange, &error);
  }
  qx_cli_exit result = judge_the_post(run, &reply);
  qx_cli_reply_free(&reply);
  if(result == QX_CLI_EXIT_OK) say_task_posted(run);
  return result;
}

static void delete_the_task(window_run* run) {
  if(run->task_id == 0 || run->is_task_over) return;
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
  run->is_task_over = true;
}

static void* read_the_data_socket(void* context) {
  reading_thread* reading = context;
  qx_cli_data_read_tasks(&reading->tasks);
  return NULL;
}

static int32_t start_reading(window_run* run, reading_thread* reading,
                             qx_cli_spool* spool, ft_err* error) {
  memset(reading, 0, sizeof *reading);
  reading->client = *run->client;
  memset(&reading->client.connection, 0, sizeof reading->client.connection);
  reading->client.stop_or_null = &reading->is_stop_asked;
  reading->client.on_notice = NULL;
  qx_cli_data_tasks_begin(&reading->tasks, &reading->client, run->session.token,
                          reading->list, TASKS_ONE_WINDOW_READS);
  if(qx_cli_data_tasks_add(&reading->tasks, run->task_id, spool, error) != 0) {
    qx_cli_data_tasks_end(&reading->tasks);
    return -1;
  }
  qx_cli_data_tasks_close(&reading->tasks);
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
  if(is_asked) qx_cli_ask_to_stop(&reading->is_stop_asked);
  pthread_join(reading->thread, NULL);
  qx_cli_data_tasks_end(&reading->tasks);
  reading->is_running = false;
}

static int32_t open_the_dng_file(dng_sink* sink, ft_err* error) {
  int descriptor =
    open(sink->path, O_WRONLY | O_CREAT | O_EXCL, (mode_t)DNG_FILE_MODE);
  if(descriptor < 0) {
    return ft_fail(error, "%s: %s", sink->path, strerror(errno));
  }
  sink->file = fdopen(descriptor, "wb");
  if(sink->file == NULL) {
    int said = errno;
    close(descriptor);
    remove(sink->path);
    return ft_fail(error, "%s: %s", sink->path, strerror(said));
  }
  return 0;
}

static void drop_the_dng(dng_sink* sink) {
  if(sink->handle > 0) ftw_dng_abort(sink->engine, sink->handle);
  sink->handle = 0;
  if(sink->file != NULL) {
    fclose(sink->file);
    sink->file = NULL;
  }
  if(sink->path[0] != '\0' && sink->is_written == false) remove(sink->path);
}

static int32_t put_bytes(dng_sink* sink, const uint8_t* bytes, size_t length,
                         ft_err* error) {
  if(length == 0) return 0;
  if(fwrite(bytes, 1, length, sink->file) != length) {
    return ft_fail(error, "%s: %s", sink->path, strerror(errno));
  }
  sink->bytes += length;
  return 0;
}

static int32_t write_dng_words(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const dng_sink* sink = context;
  const qx_cli_part* window = qx_cli_parts_window_or_null(&sink->parts);
  char ppi[QX_CLI_RECORD_WORD_BYTES] = "";
  char bin[QX_CLI_RECORD_WORD_BYTES] = "";
  qx_cli_record_header_word(window->header, window->header_length, "ppi", ppi);
  qx_cli_record_header_word(window->header, window->header_length, "bin", bin);
  ft_append_text(out, "{\"ppi\":");
  qx_json_write_string(ppi, out);
  ft_append_text(out, ",\"bin\":");
  qx_json_write_string(bin, out);
  ft_append_text(out, ",\"scan\":");
  qx_json_write_string(sink->name, out);
  ft_append_text(out, "}");
  return 0;
}

static qx_json* ask_dng_words(dng_sink* sink, ft_err* error) {
  char* words = qx_write_into_new_text(write_dng_words, sink, error);
  if(words == NULL) return NULL;
  int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS];
  qx_cli_engine_local_clock(clock);
  int status = ftw_dng_text(sink->engine, words, strlen(words), clock,
                            QX_CLI_ENGINE_CLOCK_PARTS);
  free(words);
  return qx_cli_engine_json_answer(sink->engine, status, "DNG words", error);
}

static int32_t begin_the_dng(dng_sink* sink, ft_err* error) {
  const qx_cli_part* window = qx_cli_parts_window_or_null(&sink->parts);
  if(window == NULL) return ft_fail(error, "window: lines before its header");
  const qx_cli_part* calibrated =
    qx_cli_parts_calibration_of(&sink->parts, window);
  qx_json* words = ask_dng_words(sink, error);
  if(words == NULL) return -1;
  const char* description = qx_cli_text_member_or_empty(words, "description");
  const char* date = qx_cli_text_member_or_empty(words, "date");
  int handle = ftw_dng_begin(
    sink->engine, FRAME_NUMBER_OF_THE_WHOLE_WINDOW,
    (const unsigned short*)(const void*)calibrated->cal, calibrated->cal_length,
    window->has_faul ? (const char*)window->faul : NULL, window->faul_length,
    window->header, window->header_length, description, strlen(description),
    date, strlen(date));
  qx_json_free(words);
  if(handle < 0) return ft_fail(error, "%s", ftw_error(sink->engine));
  sink->handle = handle;
  return put_bytes(sink, ftw_out(sink->engine), ftw_out_len(sink->engine),
                   error);
}

static int32_t end_the_dng(dng_sink* sink, ft_err* error) {
  int handle = sink->handle;
  sink->handle = 0;
  qx_json* ended = qx_cli_engine_json_answer(
    sink->engine, ftw_dng_end(sink->engine, handle), "DNG", error);
  if(ended == NULL) return -1;
  double engine_bytes = qx_cli_number_member_or_zero(ended, "bytes");
  qx_json_free(ended);
  if(engine_bytes != (double)sink->bytes) {
    return ft_fail(error, "%s: %llu bytes written, the engine gave %.0f",
                   sink->path, (unsigned long long)sink->bytes, engine_bytes);
  }
  FILE* file = sink->file;
  sink->file = NULL;
  if(fclose(file) != 0) {
    return ft_fail(error, "%s: %s", sink->path, strerror(errno));
  }
  sink->is_written = true;
  return 0;
}

static int32_t feed_the_lines(dng_sink* sink, ft_err* error) {
  qx_cli_parts* parts = &sink->parts;
  if(sink->handle == 0 || parts->window_lines_length == 0) {
    qx_cli_parts_forget_window_lines(parts);
    return 0;
  }
  int rows_left =
    ftw_dng_lines(sink->engine, sink->handle,
                  (const unsigned short*)(const void*)parts->window_lines,
                  parts->window_lines_length);
  qx_cli_parts_forget_window_lines(parts);
  if(rows_left < 0) return ft_fail(error, "%s", ftw_error(sink->engine));
  if(put_bytes(sink, ftw_out(sink->engine), ftw_out_len(sink->engine), error) !=
     0) {
    return -1;
  }
  return rows_left == 0 ? end_the_dng(sink, error) : 0;
}

static int32_t take_the_lines(dng_sink* sink, ft_err* error) {
  bool is_first_line = sink->is_written == false &&
                       sink->handle == 0 &&
                       sink->parts.window_lines_length > 0;
  if(is_first_line && begin_the_dng(sink, error) != 0) return -1;
  return feed_the_lines(sink, error);
}

static qx_cli_replay_step take_into_the_dng(void* context,
                                            const qx_cli_record* record,
                                            ft_err* error) {
  dng_sink* sink = context;
  if(qx_cli_parts_take(&sink->parts, record, error) != 0) {
    return QX_CLI_REPLAY_BROKEN;
  }
  if(sink->parts.is_failed) {
    ft_fail(error, "%s", sink->parts.failed_why.message);
    return QX_CLI_REPLAY_BROKEN;
  }
  if(take_the_lines(sink, error) != 0) return QX_CLI_REPLAY_BROKEN;
  if(sink->parts.is_ended == false) return QX_CLI_REPLAY_MORE;
  if(sink->is_written) return QX_CLI_REPLAY_ENOUGH;
  if(sink->handle == 0) {
    ft_fail(error, "the window ended before its lines");
    return QX_CLI_REPLAY_BROKEN;
  }
  return end_the_dng(sink, error) == 0 ? QX_CLI_REPLAY_ENOUGH
                                       : QX_CLI_REPLAY_BROKEN;
}

static const char* why_the_replay_failed(qx_cli_replay_outcome outcome,
                                         const reading_thread* reading,
                                         const ft_err* error) {
  switch(outcome) {
    case QX_CLI_REPLAY_DONE:
      return NULL;
    case QX_CLI_REPLAY_STOPPED:
      return "stopped";
    case QX_CLI_REPLAY_FAILED:
      return error->message;
    case QX_CLI_REPLAY_RAN_OUT:
      return reading->list[0].error.message[0] != '\0'
               ? reading->list[0].error.message
               : "the data ended before the window's end";
  }
  return NULL;
}

static qx_cli_exit replay_into_the_dng(window_run* run, qx_cli_spool* spool,
                                       dng_sink* sink) {
  ft_err error = {""};
  reading_thread* reading = malloc(sizeof *reading);
  if(reading == NULL) {
    ft_fail(&error, "out of memory");
    return fail_with(&error);
  }
  if(start_reading(run, reading, spool, &error) != 0) {
    free(reading);
    return fail_with(&error);
  }
  qx_cli_replay_source source = {
    spool, run->spool_path, run->options->stop, take_into_the_dng, NULL, sink};
  qx_cli_replay_outcome outcome = qx_cli_replay(&source, &error);
  stop_reading(reading, outcome != QX_CLI_REPLAY_DONE);
  run->is_task_over = reading->list[0].outcome == QX_CLI_DATA_ENDED;
  const char* why = why_the_replay_failed(outcome, reading, &error);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(why != NULL) {
    fprintf(stderr, "qx: window %s: %s\n", run->name, why);
    result = QX_CLI_EXIT_FAILED;
  }
  free(reading);
  return result;
}

static qx_cli_exit stream_the_window(window_run* run, dng_sink* sink) {
  ft_err error = {""};
  qx_cli_spool spool;
  if(qx_cli_spool_path(STRIP_LABEL_OF_A_RAW_WINDOW, run->name, run->boot,
                       run->task_id, run->spool_path, &error) != 0 ||
     qx_cli_spool_create(&spool, run->spool_path, &error) != 0) {
    run->spool_path[0] = '\0';
    return fail_with(&error);
  }
  qx_cli_exit result = replay_into_the_dng(run, &spool, sink);
  qx_cli_spool_close(&spool);
  return result;
}

static void say_written(const window_run* run, const dng_sink* sink) {
  if(run->options->is_json) {
    qx_cli_json_field file = {"file", QX_CLI_FIELD_TEXT, sink->path, 0, NULL};
    qx_cli_print_json_line("written", &file, 1);
  }
  fprintf(stderr, "qx: %s written\n", sink->path);
}

static qx_cli_exit window_in_control(window_run* run, dng_sink* sink) {
  qx_cli_exit result = read_boot(run);
  if(result != QX_CLI_EXIT_OK) return result;
  name_the_window(run);
  sink->name = run->name;
  snprintf(sink->path, sizeof sink->path, "%s.dng", run->name);
  ft_err error = {""};
  if(open_the_dng_file(sink, &error) != 0) {
    sink->path[0] = '\0';
    return fail_with(&error);
  }
  result = post_the_window(run);
  if(result == QX_CLI_EXIT_OK) {
    qx_cli_parts_check_dark_lines_of_new_scan(&sink->parts, run->boot,
                                              run->task_id);
    result = stream_the_window(run, sink);
  }
  if(result == QX_CLI_EXIT_OK) say_written(run, sink);
  if(result != QX_CLI_EXIT_OK) delete_the_task(run);
  drop_the_dng(sink);
  if(run->spool_path[0] != '\0') {
    qx_cli_develop_remove_spool(run->spool_path, run->options->is_spool_kept,
                                result == QX_CLI_EXIT_OK);
  }
  return result;
}

qx_cli_exit qx_cli_window(qx_cli_client* client,
                          const qx_cli_window_options* options) {
  window_run* run = calloc(1, sizeof *run);
  dng_sink* sink = calloc(1, sizeof *sink);
  ftw* engine = ftw_new();
  if(run == NULL || sink == NULL || engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    free(run);
    free(sink);
    ftw_free(engine);
    return QX_CLI_EXIT_FAILED;
  }
  run->client = client;
  run->options = options;
  run->engine = engine;
  sink->engine = engine;
  qx_cli_parts_begin(&sink->parts, engine);
  qx_cli_exit result =
    qx_cli_claim_control(client, options->is_take_over, &run->session);
  if(result == QX_CLI_EXIT_OK) {
    ft_err error = {""};
    qx_cli_keeper keeper;
    if(qx_cli_keeper_start(&keeper, client, run->session.token, &error) != 0) {
      result = fail_with(&error);
    } else {
      result = window_in_control(run, sink);
      qx_cli_dark_store_what_the_scans_showed(client, run->session.token,
                                              run->engine);
      qx_cli_keeper_stop(&keeper);
    }
    qx_cli_release_control(client, &run->session);
  }
  qx_cli_parts_free(&sink->parts);
  ftw_free(engine);
  free(sink);
  free(run);
  return result;
}
