/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_print.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_develop.h"
#include "qx_cli_engine.h"
#include "qx_cli_frames.h"
#include "qx_cli_library.h"
#include "qx_cli_render.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_viewer.h"
#include "qx_text.h"

#define FOCUS_PROBE_TOGGLE_OFF_AS_THE_CLI_SCANS 0
#define WORDS_BYTES 256

typedef struct sync_facts {
  const qx_json* scan;
  const qx_json* decoded;
  const qx_json* print_state;
  const qx_json* film;
} sync_facts;

int32_t qx_cli_print_read_whole_number(const char* text, const char* what,
                                       int32_t* number, ft_err* error) {
  char* end = NULL;
  errno = 0;
  long value = strtol(text, &end, 10);
  if(end == text ||
     *end != '\0' ||
     errno != 0 ||
     value < INT32_MIN ||
     value > INT32_MAX) {
    return ft_fail(error, "%s: %s is not a whole number", what, text);
  }
  *number = (int32_t)value;
  return 0;
}

static int32_t read_four_numbers(
  const char* option, const char* text, const char* names_and_example,
  int32_t numbers[QX_CLI_RECIPE_NUMBERS_PER_LIST], ft_err* error) {
  const char* at = text;
  for(uint32_t index = 0; index < QX_CLI_RECIPE_NUMBERS_PER_LIST; index++) {
    char* end = NULL;
    errno = 0;
    long value = strtol(at, &end, 10);
    char wanted_after = index + 1 < QX_CLI_RECIPE_NUMBERS_PER_LIST ? ',' : '\0';
    if(end == at ||
       *end != wanted_after ||
       errno != 0 ||
       value < INT32_MIN ||
       value > INT32_MAX) {
      return ft_fail(error, "%s %s: four whole numbers %s", option, text,
                     names_and_example);
    }
    numbers[index] = (int32_t)value;
    at = end + 1;
  }
  return 0;
}

int32_t qx_cli_print_read_clicks(
  const char* text, int32_t cmyd_clicks[QX_CLI_RECIPE_NUMBERS_PER_LIST],
  ft_err* error) {
  return read_four_numbers("--clicks", text, "c,m,y,d (as 1,0,-2,0)",
                           cmyd_clicks, error);
}

int32_t qx_cli_print_read_tone(const char* text,
                               int32_t tone[QX_CLI_RECIPE_NUMBERS_PER_LIST],
                               ft_err* error) {
  return read_four_numbers("--tone", text,
                           "blacks,shadows,highlights,whites (as 10,40,0,-5)",
                           tone, error);
}

const char* qx_cli_print_paper_id(const char* paper_word) {
  if(strcmp(paper_word, QX_CLI_PRINT_OWN_PAPER_WORD) == 0) return "";
  return paper_word;
}

bool qx_cli_print_has_frame_settings(const qx_cli_print_settings* settings) {
  return settings->has_clicks ||
         settings->has_tone ||
         settings->has_rotate ||
         settings->name_or_null != NULL;
}

static bool has_settings(const qx_cli_print_settings* settings) {
  return settings->emulsion_or_null != NULL ||
         settings->paper_or_null != NULL ||
         qx_cli_print_has_frame_settings(settings);
}

static int32_t engine_step(ftw* engine, int status, const char* what,
                           ft_err* error) {
  if(status < 0) return ft_fail(error, "%s: %s", what, ftw_error(engine));
  return 0;
}

static void say_dropped_clicks(int dropped, bool is_json) {
  if(dropped <= 0) return;
  char words[WORDS_BYTES];
  snprintf(words, sizeof words, "%d frame(s) lost clicks this film cannot take",
           dropped);
  qx_cli_develop_tell(is_json, 0, words, true);
}

typedef struct name_facts {
  const qx_cli_print_options* options;
  const qx_cli_scan_file* file;
} name_facts;

static int32_t write_name_facts(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const name_facts* facts = context;
  const qx_cli_print_options* options = facts->options;
  ft_append_text(out, "{\"strip\":");
  qx_json_write_string(facts->file->place.folder, out);
  ft_append_format(
    out, ",\"n\":%d,\"typed\":",
    (int)qx_cli_library_frame_number_or_0(
      facts->file->scan, options->frame_or_0_for_every_scanned_frame));
  qx_json_write_string(options->settings.name_or_null, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t set_the_name(ftw* engine, const qx_cli_print_options* options,
                            const qx_cli_scan_file* file, ft_err* error) {
  name_facts facts = {options, file};
  qx_json* named =
    qx_cli_engine_print_rule(engine, "name", write_name_facts, &facts, error);
  if(named == NULL) return -1;
  int32_t result = engine_step(
    engine,
    ftw_print_set_name(engine, options->frame_or_0_for_every_scanned_frame,
                       qx_cli_text_member_or_empty(named, "name")),
    "--name", error);
  qx_json_free(named);
  return result;
}

static int32_t set_the_paper(ftw* engine, const qx_cli_print_options* options,
                             const qx_json* scan, ft_err* error) {
  const char* paper = qx_cli_print_paper_id(options->settings.paper_or_null);
  int32_t frame = options->frame_or_0_for_every_scanned_frame;
  if(frame > 0) {
    return engine_step(engine, ftw_print_frame_paper(engine, frame, paper),
                       "--paper", error);
  }
  int32_t result =
    engine_step(engine, ftw_print_paper(engine, paper), "--paper", error);
  const qx_json* frames = qx_json_get(scan, "frames");
  for(const qx_json* entry = frames != NULL ? frames->first : NULL;
      result == 0 && entry != NULL; entry = entry->next) {
    const qx_json* n = qx_json_get(entry, "n");
    if(n == NULL || n->type != QX_JSON_NUMBER) continue;
    result = engine_step(
      engine, ftw_print_frame_paper(engine, (int32_t)n->number, paper),
      "--paper", error);
  }
  return result;
}

static int32_t set_the_print(ftw* engine, const qx_cli_print_options* options,
                             const qx_cli_scan_file* file, ft_err* error) {
  const qx_cli_print_settings* settings = &options->settings;
  int32_t frame = options->frame_or_0_for_every_scanned_frame;
  int32_t result = 0;
  if(settings->emulsion_or_null != NULL) {
    int dropped = ftw_print_emulsion(engine, settings->emulsion_or_null);
    result = engine_step(engine, dropped, "--emulsion", error);
    if(result == 0) say_dropped_clicks(dropped, options->is_json);
  }
  if(result == 0 && settings->paper_or_null != NULL) {
    result = set_the_paper(engine, options, file->scan, error);
  }
  if(result == 0 && settings->has_clicks) {
    const int32_t* clicks = settings->cmyd_clicks;
    result = engine_step(engine,
                         ftw_print_clicks(engine, frame, clicks[0], clicks[1],
                                          clicks[2], clicks[3]),
                         "--clicks", error);
  }
  if(result == 0 && settings->has_tone) {
    const int32_t* tone = settings->tone;
    result = engine_step(
      engine,
      ftw_print_set_tone(engine, frame, tone[0], tone[1], tone[2], tone[3]),
      "--tone", error);
  }
  if(result == 0 && settings->has_rotate) {
    result = engine_step(
      engine, ftw_print_rotate(engine, frame, settings->clockwise_degrees),
      "--rotate", error);
  }
  if(result == 0 && settings->name_or_null != NULL) {
    result = set_the_name(engine, options, file, error);
  }
  return result;
}

static void write_frame_numbers(const qx_json* scan, ft_text_buffer* out) {
  ft_append_text(out, "[");
  const qx_json* frames = qx_json_get(scan, "frames");
  bool is_first = true;
  for(const qx_json* entry = frames != NULL ? frames->first : NULL;
      entry != NULL; entry = entry->next) {
    const qx_json* n = qx_json_get(entry, "n");
    if(n == NULL || n->type != QX_JSON_NUMBER) continue;
    if(is_first == false) ft_append_text(out, ",");
    qx_json_write(n, out);
    is_first = false;
  }
  ft_append_text(out, "]");
}

static void write_member_or(const qx_json* object, const char* key,
                            const char* otherwise, ft_text_buffer* out) {
  const qx_json* value = qx_json_get(object, key);
  if(value != NULL) {
    qx_json_write(value, out);
  } else {
    ft_append_text(out, otherwise);
  }
}

static int32_t write_sync_facts(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const sync_facts* facts = context;
  ft_append_text(out, "{\"frames\":");
  write_frame_numbers(facts->scan, out);
  ft_append_text(out, ",\"decision\":");
  write_member_or(facts->decoded, "dec", "{}", out);
  ft_append_text(out, ",\"scan_ppi\":");
  write_member_or(facts->scan, "ppi", "null", out);
  ft_append_text(out, ",\"ppi\":");
  write_member_or(facts->decoded, "ppi", "{}", out);
  ft_append_format(out, ",\"focus_probe_on\":%d,\"fastest\":",
                   FOCUS_PROBE_TOGGLE_OFF_AS_THE_CLI_SCANS);
  write_member_or(facts->decoded, "fastest", "{}", out);
  ft_append_text(out, ",\"dust\":");
  write_member_or(facts->decoded, "dust", "{}", out);
  ft_append_text(out, ",\"detail\":");
  write_member_or(facts->decoded, "detail", "{}", out);
  ft_append_text(out, ",\"print\":");
  qx_cli_frames_write_print(facts->print_state, out);
  ft_append_text(out, ",\"film\":");
  qx_json_write(facts->film, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t keep_the_print(ftw* engine, qx_cli_scan_file* file,
                              ft_err* error) {
  qx_json* decoded = qx_cli_scan_file_decode(file, error);
  qx_json* print_state =
    decoded != NULL ? qx_cli_engine_json_answer(engine, ftw_print_state(engine),
                                                "print state", error)
                    : NULL;
  qx_json* film = print_state != NULL
                    ? qx_cli_engine_json_answer(engine, ftw_print_film(engine),
                                                "print film", error)
                    : NULL;
  int32_t result = -1;
  if(film != NULL) {
    sync_facts facts = {file->scan, decoded, print_state, film};
    qx_json* change =
      qx_cli_engine_rule(engine, "sync", write_sync_facts, &facts, error);
    char* text = change != NULL ? qx_json_to_text(change) : NULL;
    if(text != NULL) {
      result =
        qx_cli_scan_file_change(file, qx_cli_engine_write_text, text, error);
    }
    free(text);
    qx_json_free(change);
  }
  qx_json_free(decoded);
  qx_json_free(print_state);
  qx_json_free(film);
  return result;
}

static bool open_the_scan(ftw* engine, const char* library_folder,
                          const qx_cli_place* place, qx_cli_scan_file* file) {
  ft_err error = {""};
  qx_json* read =
    qx_cli_library_read_state(engine, library_folder, place, &error);
  if(read == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    return false;
  }
  bool is_opened = false;
  if(qx_cli_library_is_opened_or_say_why(place, read)) {
    char* text = qx_json_to_text(qx_json_get(read, "scan"));
    int32_t taken = text != NULL
                      ? qx_cli_scan_file_take(file, engine, library_folder,
                                              place, text, &error)
                      : ft_fail(&error, "out of memory");
    free(text);
    is_opened = taken == 0;
    if(is_opened == false) fprintf(stderr, "qx: %s\n", error.message);
  }
  qx_json_free(read);
  return is_opened;
}

static int32_t change_the_print(ftw* engine,
                                const qx_cli_print_options* options,
                                qx_cli_scan_file* file, ft_err* error) {
  char* text = qx_cli_scan_file_text(file);
  if(text == NULL) return ft_fail(error, "out of memory");
  int32_t status = qx_cli_engine_open_print(engine, text, error);
  free(text);
  if(status != 0 || set_the_print(engine, options, file, error) != 0) {
    return -1;
  }
  return keep_the_print(engine, file, error);
}

static uint32_t find_scanned_frames(const qx_json* scan,
                                    int32_t frames[QX_CLI_RENDER_FRAMES_MAX]) {
  uint32_t count = 0;
  const qx_json* list = qx_json_get(scan, "frames");
  for(const qx_json* entry = list != NULL ? list->first : NULL;
      entry != NULL && count < QX_CLI_RENDER_FRAMES_MAX; entry = entry->next) {
    const qx_json* n = qx_json_get(entry, "n");
    if(n == NULL ||
       n->type != QX_JSON_NUMBER ||
       qx_json_is_js_truthy(qx_json_get(entry, "raw")) == false) {
      continue;
    }
    frames[count++] = (int32_t)n->number;
  }
  return count;
}

static qx_cli_exit print_a_preview(ftw* engine,
                                   const qx_cli_print_options* options,
                                   const qx_cli_place* place,
                                   uint32_t* frames_found) {
  qx_cli_scan_file file;
  memset(&file, 0, sizeof file);
  if(open_the_scan(engine, options->library_folder, place, &file) == false) {
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  int32_t result = 0;
  if(has_settings(&options->settings)) {
    result = change_the_print(engine, options, &file, &error);
  }
  int32_t frames[QX_CLI_RENDER_FRAMES_MAX];
  uint32_t count = 0;
  if(options->frame_or_0_for_every_scanned_frame > 0) {
    frames[count++] = options->frame_or_0_for_every_scanned_frame;
  } else {
    count = find_scanned_frames(file.scan, frames);
  }
  qx_cli_scan_file_free(&file);
  *frames_found += count;
  if(result != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  if(count == 0) return QX_CLI_EXIT_OK;
  return qx_cli_render_frames(engine, options->library_folder, place, frames,
                              count, options->is_json);
}

qx_cli_exit qx_cli_print(const qx_cli_print_options* options) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  qx_cli_print_options chosen = *options;
  qx_cli_place* places = NULL;
  uint32_t count = 0;
  qx_cli_exit exit_code = QX_CLI_EXIT_OK;
  if(qx_cli_viewer_find_places(engine, options->library_folder,
                               options->scan_name,
                               options->frame_or_0_for_every_scanned_frame,
                               &chosen.frame_or_0_for_every_scanned_frame,
                               &places, &count, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    exit_code = QX_CLI_EXIT_FAILED;
  }
  uint32_t frames_found = 0;
  for(uint32_t index = 0; index < count; index++) {
    if(print_a_preview(engine, &chosen, &places[index], &frames_found) !=
       QX_CLI_EXIT_OK) {
      exit_code = QX_CLI_EXIT_FAILED;
    }
  }
  if(exit_code == QX_CLI_EXIT_OK && frames_found == 0) {
    fprintf(stderr, "qx: scan %s has no scanned frame to print\n",
            options->scan_name);
    exit_code = QX_CLI_EXIT_FAILED;
  }
  free(places);
  ftw_free(engine);
  return exit_code;
}
