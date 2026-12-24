/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_develop.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "qx_cli_engine.h"
#include "qx_cli_faulty.h"
#include "qx_cli_preview.h"
#include "qx_cli_render.h"
#include "qx_cli_spool.h"
#include "qx_cli_tasks.h"
#include "qx_cli_writer.h"
#include "qx_json.h"

#define HOLDERS_BESIDE_THE_SPOOLS "holders.json"
#define PREVIEW_SPOOL_PREFIX "strip@"
#define SPOOL_FILE_ENDING ".rec"
#define PREVIEW_SPOOL_NAME "strip"
#define WRITTEN_FILE_BYTES \
  (sizeof "scans/" + QX_CLI_PLACE_FOLDER_BYTES + QX_CLI_LIBRARY_PATH_BYTES)
#define LEDGER_BOOT 0
#define LEDGER_TASK 1
#define LEDGER_FRAME 2
#define LEDGER_ROW_PARTS 3

typedef struct develop_run {
  const qx_cli_develop_options* options;
  ftw* engine;
  qx_cli_scan_file scan;
  bool has_scan;
  bool is_slide;
  int32_t first_frame;
  char holder[FT_HOLDER_ID_MAX];
  qx_cli_spool_named named;
  char strip_spool[QX_CLI_SPOOL_PATH_BYTES];
  qx_cli_posted_task task;
  ft_defects more_faulty_pixels;
} develop_run;

void qx_cli_develop_tell(bool is_json, int32_t frame, const char* text,
                         bool is_bad) {
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"frame", QX_CLI_FIELD_NUMBER, NULL, frame, NULL},
      {"text", QX_CLI_FIELD_TEXT, text, 0, NULL},
      {"bad", QX_CLI_FIELD_NUMBER, NULL, is_bad ? 1 : 0, NULL}};
    qx_cli_print_json_line("say", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: %s\n", text);
}

void qx_cli_develop_tell_written(bool is_json, const char* scan_folder,
                                 const char* inside_the_scan) {
  if(is_json == false) return;
  char file[WRITTEN_FILE_BYTES];
  snprintf(file, sizeof file, "scans/%s/%s", scan_folder, inside_the_scan);
  qx_cli_json_field written = {"file", QX_CLI_FIELD_TEXT, file, 0, NULL};
  qx_cli_print_json_line("written", &written, 1);
}

static int32_t holders_path_beside(const char* spool_path,
                                   char path[QX_CLI_SPOOL_PATH_BYTES],
                                   ft_err* error) {
  const char* last_slash = strrchr(spool_path, '/');
  int folder_length = last_slash != NULL ? (int)(last_slash - spool_path) : 1;
  const char* folder = last_slash != NULL ? spool_path : ".";
  int written = snprintf(path, QX_CLI_SPOOL_PATH_BYTES, "%.*s/%s",
                         folder_length, folder, HOLDERS_BESIDE_THE_SPOOLS);
  if(written < 0 || written >= QX_CLI_SPOOL_PATH_BYTES) {
    return ft_fail(error, "the holders' path is too long");
  }
  return 0;
}

int32_t qx_cli_develop_keep_holders(const char* spool_path,
                                    const char* holders_json, size_t length,
                                    ft_err* error) {
  char path[QX_CLI_SPOOL_PATH_BYTES];
  if(holders_path_beside(spool_path, path, error) != 0) return -1;
  FILE* file = fopen(path, "wb");
  bool is_written =
    file != NULL && fwrite(holders_json, 1, length, file) == length;
  if(file != NULL && fclose(file) != 0) is_written = false;
  if(is_written == false) return ft_fail(error, "%s: cannot be written", path);
  return 0;
}

static bool is_only_the_holders_left(const char* folder_path) {
  DIR* folder = opendir(folder_path);
  if(folder == NULL) return false;
  bool is_only_the_holders = true;
  for(struct dirent* entry = readdir(folder); entry != NULL;
      entry = readdir(folder)) {
    if(strcmp(entry->d_name, ".") != 0 &&
       strcmp(entry->d_name, "..") != 0 &&
       strcmp(entry->d_name, HOLDERS_BESIDE_THE_SPOOLS) != 0) {
      is_only_the_holders = false;
    }
  }
  closedir(folder);
  return is_only_the_holders;
}

void qx_cli_develop_remove_spool(const char* path, bool is_kept,
                                 bool is_whole) {
  if(is_kept || is_whole == false) {
    fprintf(stderr, "qx: spool kept: %s\n", path);
    return;
  }
  remove(path);
  char folder[QX_CLI_SPOOL_PATH_BYTES];
  snprintf(folder, sizeof folder, "%s", path);
  char* last_slash = strrchr(folder, '/');
  if(last_slash == NULL) return;
  *last_slash = '\0';
  char holders[QX_CLI_SPOOL_PATH_BYTES];
  ft_err error = {""};
  if(is_only_the_holders_left(folder) &&
     holders_path_beside(path, holders, &error) == 0) {
    remove(holders);
  }
  rmdir(folder);
}

static void* read_whole_file_or_null(const char* path, size_t* length) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return NULL;
  char* bytes = NULL;
  size_t capacity = 0;
  *length = 0;
  for(;;) {
    if(*length == capacity) {
      capacity = capacity ? capacity * 2 : 4096;
      char* grown = realloc(bytes, capacity);
      if(grown == NULL) {
        free(bytes);
        fclose(file);
        return NULL;
      }
      bytes = grown;
    }
    size_t got = fread(bytes + *length, 1, capacity - *length, file);
    if(got == 0) break;
    *length += got;
  }
  fclose(file);
  return bytes;
}

static int32_t read_the_holder(develop_run* run, ft_err* error) {
  qx_json* facts = qx_cli_scan_file_facts(&run->scan, error);
  if(facts == NULL) return -1;
  snprintf(run->holder, sizeof run->holder, "%s",
           qx_cli_text_member_or_empty(facts, "holder"));
  qx_json_free(facts);
  return 0;
}

#define HOLDERS_BESIDE_THE_SPOOL_UNREAD                                    \
  "the spool's holders.json cannot be read; for a spool kept before this " \
  "qx, save the scan server's GET /api/holders beside it as holders.json"

static int32_t load_the_holders_beside(develop_run* run, ft_err* error) {
  char path[QX_CLI_SPOOL_PATH_BYTES];
  if(holders_path_beside(run->options->spool_path, path, error) != 0) {
    return -1;
  }
  size_t length = 0;
  char* holders = read_whole_file_or_null(path, &length);
  if(holders == NULL) {
    return ft_fail(error, "%s", HOLDERS_BESIDE_THE_SPOOL_UNREAD);
  }
  int loaded = ftw_holders_load(run->engine, holders, length);
  free(holders);
  if(loaded < 0) return ft_fail(error, "%s: %s", path, ftw_error(run->engine));
  return 0;
}

int32_t qx_cli_develop_read_film(qx_cli_scan_file* scan, bool* is_slide,
                                 ft_err* error) {
  qx_json* facts = qx_cli_scan_file_facts(scan, error);
  if(facts == NULL) return -1;
  *is_slide = qx_json_string_is(qx_json_get(facts, "film"), "slide");
  qx_json_free(facts);
  return 0;
}

static bool is_preview_spool(const char* file) {
  size_t length = strlen(file);
  size_t ending = strlen(SPOOL_FILE_ENDING);
  return strncmp(file, PREVIEW_SPOOL_PREFIX, strlen(PREVIEW_SPOOL_PREFIX)) ==
           0 &&
         length > ending &&
         strcmp(file + length - ending, SPOOL_FILE_ENDING) == 0;
}

static int32_t find_the_preview_spool(develop_run* run, ft_err* error) {
  DIR* folder = opendir(run->named.folder);
  if(folder == NULL) {
    return ft_fail(error, "%s: cannot be read", run->named.folder);
  }
  uint32_t found = 0;
  for(struct dirent* entry = readdir(folder); entry != NULL;
      entry = readdir(folder)) {
    if(is_preview_spool(entry->d_name) == false) continue;
    found++;
    snprintf(run->strip_spool, sizeof run->strip_spool, "%s%s",
             run->named.folder, entry->d_name);
  }
  closedir(folder);
  if(found != 1) {
    return ft_fail(error,
                   "%s: needs exactly one kept preview spool %s*%s beside it, "
                   "found %u",
                   run->named.folder, PREVIEW_SPOOL_PREFIX, SPOOL_FILE_ENDING,
                   (unsigned)found);
  }
  return 0;
}

static void repair_the_listed_pixels_too(const develop_run* run,
                                         qx_cli_parts* parts) {
  if(run->options->faulty_file_or_null == NULL) return;
  qx_cli_parts_repair_too(parts, &run->more_faulty_pixels);
}

static int32_t restream_the_preview(develop_run* run, ft_err* error) {
  qx_cli_preview preview;
  qx_cli_preview_begin(&preview, run->engine, run->is_slide, run->first_frame,
                       NULL, NULL);
  qx_cli_preview_set_holder(&preview, run->holder);
  repair_the_listed_pixels_too(run, &preview.parts);
  qx_cli_replay_outcome outcome =
    qx_cli_preview_replay(&preview, NULL, run->strip_spool, NULL, error);
  int32_t result = 0;
  if(outcome == QX_CLI_REPLAY_RAN_OUT) {
    result = ft_fail(error, "%s: the preview does not end", run->strip_spool);
  } else if(outcome != QX_CLI_REPLAY_DONE) {
    result = -1;
  }
  if(result == 0) result = qx_cli_preview_end(&preview, error);
  qx_cli_preview_free(&preview);
  return result;
}

static int32_t own_the_job(develop_run* run, ft_err* error) {
  const char* job = qx_cli_scan_file_text_or_empty(&run->scan, "job");
  const char* detected = qx_cli_scan_file_text_or_empty(&run->scan, "detected");
  ftw* engine = run->engine;
  if(job[0] == '\0') {
    return ft_fail(error, "scan %s has no job: nothing planned to develop",
                   run->scan.place.id);
  }
  bool is_structural = strcmp(job, detected) != 0 &&
                       ftw_job_is_structural(engine, job, strlen(job)) == 1;
  int status = is_structural ? ftw_frames_set(engine, job, strlen(job))
                             : ftw_stream_windows(engine, job, strlen(job));
  if(status < 0 || ftw_plan_load(engine, job, strlen(job)) < 0) {
    return ft_fail(error, "job: %s", ftw_error(engine));
  }
  char* text = qx_cli_scan_file_text(&run->scan);
  if(text == NULL) return ft_fail(error, "out of memory");
  int32_t opened = qx_cli_engine_open_print(engine, text, error);
  free(text);
  return opened;
}

static int32_t find_the_window(develop_run* run, ft_err* error) {
  qx_json* facts = qx_cli_scan_file_facts(&run->scan, error);
  if(facts == NULL) return -1;
  const char* holder = qx_cli_text_member_or_empty(facts, "holder");
  int32_t result = 0;
  if(holder[0] == '\0') {
    result = ft_fail(error, "scan %s has no holder", run->scan.place.id);
  } else if(ftw_focusmap_load(run->engine, NULL, 0) < 0) {
    result = ft_fail(error, "focus map: %s", ftw_error(run->engine));
  } else {
    result = qx_cli_tasks_find_planned(run->engine, run->scan.place.id, holder,
                                       run->named.name, &run->task, error);
  }
  qx_json_free(facts);
  return result;
}

static uint32_t read_frames_written(develop_run* run,
                                    int32_t written[QX_CLI_WRITER_FRAMES_MAX],
                                    ft_err* error) {
  qx_json* decoded = qx_cli_scan_file_decode(&run->scan, error);
  if(decoded == NULL) return 0;
  uint32_t count = 0;
  const qx_json* ledger = qx_json_get(decoded, "ledger");
  for(const qx_json* row = ledger != NULL ? ledger->first : NULL;
      row != NULL && count < QX_CLI_WRITER_FRAMES_MAX; row = row->next) {
    const qx_json* parts[LEDGER_ROW_PARTS] = {NULL, NULL, NULL};
    uint32_t at = 0;
    for(const qx_json* part = row->first; part != NULL && at < LEDGER_ROW_PARTS;
        part = part->next) {
      parts[at++] = part;
    }
    if(at < LEDGER_ROW_PARTS ||
       parts[LEDGER_BOOT]->number != run->named.boot ||
       parts[LEDGER_TASK]->number != run->named.task_id) {
      continue;
    }
    written[count++] = (int32_t)parts[LEDGER_FRAME]->number;
  }
  qx_json_free(decoded);
  return count;
}

static void develop_says(void* context, int32_t frame, const char* text,
                         bool is_bad) {
  const develop_run* run = context;
  qx_cli_develop_tell(run->options->is_json, frame, text, is_bad);
}

static void develop_wrote(void* context, const char* scan_folder,
                          const char* inside_the_scan) {
  const develop_run* run = context;
  qx_cli_develop_tell_written(run->options->is_json, scan_folder,
                              inside_the_scan);
}

static qx_cli_exit write_the_window(develop_run* run) {
  qx_cli_writer_task task;
  memset(&task, 0, sizeof task);
  task.name = run->task.name;
  task.id = run->named.task_id;
  task.boot = run->named.boot;
  memcpy(task.frames, run->task.frames, sizeof task.frames);
  task.frame_count = run->task.frame_count;
  task.keys = run->task.keys;
  ft_err error = {""};
  task.written_count = read_frames_written(run, task.written, &error);
  if(error.message[0] != '\0') {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  if(task.written_count == task.frame_count) {
    fprintf(stderr, "qx: %s: every frame of it is written already\n",
            run->task.name);
    return QX_CLI_EXIT_OK;
  }
  qx_cli_writer_hooks hooks = {run,  develop_says, develop_wrote,
                               NULL, NULL,         NULL};
  qx_cli_writer* writer = malloc(sizeof *writer);
  if(writer == NULL) {
    fprintf(stderr, "qx: out of memory\n");
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_writer_begin(writer, run->engine, &run->scan, &task, &hooks);
  repair_the_listed_pixels_too(run, &writer->parts);
  ft_err lost = {"the spool ends before the window's end"};
  qx_cli_writer_write_spool(writer, NULL, run->options->spool_path, NULL,
                            &lost);
  bool is_whole = qx_cli_writer_is_whole(writer);
  int32_t left[QX_CLI_WRITER_FRAMES_MAX];
  uint32_t left_count =
    qx_cli_writer_frames_left_for_dust_removal(writer, left);
  qx_cli_writer_free(writer);
  free(writer);
  qx_cli_develop_remove_spool(run->options->spool_path,
                              run->options->is_spool_kept, is_whole);
  qx_cli_exit dusted =
    left_count > 0
      ? qx_cli_render_frames(run->engine, run->options->library_folder,
                             &run->scan.place, left, left_count,
                             run->options->is_json)
      : QX_CLI_EXIT_OK;
  return is_whole && dusted == QX_CLI_EXIT_OK ? QX_CLI_EXIT_OK
                                              : QX_CLI_EXIT_FAILED;
}

static int32_t prepare(develop_run* run, ft_err* error) {
  if(run->options->faulty_file_or_null != NULL &&
     qx_cli_faulty_read_file(run->options->faulty_file_or_null,
                             &run->more_faulty_pixels, error) != 0) {
    return -1;
  }
  if(qx_cli_spool_parse_path(run->options->spool_path, &run->named, error) !=
     0) {
    return -1;
  }
  if(strcmp(run->named.name, PREVIEW_SPOOL_NAME) == 0) {
    return ft_fail(error, "%s: a preview spool: give a window's",
                   run->options->spool_path);
  }
  const char* library = run->options->library_folder;
  qx_cli_place place;
  if(qx_cli_library_place(run->engine, library, run->named.strip, &place,
                          error) != 0 ||
     qx_cli_scan_file_read(&run->scan, run->engine, library, &place, error) !=
       0) {
    return -1;
  }
  run->has_scan = true;
  if(qx_cli_library_first_frame(run->engine, library, &place, &run->first_frame,
                                error) != 0 ||
     qx_cli_develop_read_film(&run->scan, &run->is_slide, error) != 0 ||
     read_the_holder(run, error) != 0 ||
     load_the_holders_beside(run, error) != 0 ||
     find_the_preview_spool(run, error) != 0 ||
     restream_the_preview(run, error) != 0 ||
     own_the_job(run, error) != 0) {
    return -1;
  }
  return find_the_window(run, error);
}

qx_cli_exit qx_cli_develop(const qx_cli_develop_options* options) {
  develop_run* run = calloc(1, sizeof *run);
  if(run == NULL) {
    fprintf(stderr, "qx: out of memory\n");
    return QX_CLI_EXIT_FAILED;
  }
  run->options = options;
  run->engine = ftw_new();
  qx_cli_exit result = QX_CLI_EXIT_FAILED;
  ft_err error = {""};
  if(run->engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
  } else if(prepare(run, &error) != 0) {
    fprintf(stderr, "qx: develop: %s\n", error.message);
  } else {
    result = write_the_window(run);
  }
  qx_cli_tasks_free_task(&run->task);
  if(run->has_scan) qx_cli_scan_file_free(&run->scan);
  if(run->engine != NULL) ftw_free(run->engine);
  free(run);
  return result;
}
