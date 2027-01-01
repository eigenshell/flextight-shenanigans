/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_frames.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_cli_engine.h"
#include "qx_cli_library.h"
#include "qx_frame_label.h"
#include "qx_json.h"

#define ALL_FRAMES "all"
#define JOB_FILE_BYTES_MAX (1024 * 1024)
#define DECIMAL_BASE 10
#define LETTERS_IN_THE_ALPHABET 26
#define FRAME_LETTER_BYTES 16

typedef struct sync_call {
  const qx_cli_frames* frames;
  const qx_json* decoded;
  const qx_json* print_state;
  const qx_json* film;
} sync_call;

typedef struct table_call {
  const qx_cli_frames* frames;
} table_call;

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static bool is_letter(char character) {
  return (character >= 'A' && character <= 'Z') ||
         (character >= 'a' && character <= 'z');
}

static void write_letter_of_place(int32_t place_from_1,
                                  char letter[FRAME_LETTER_BYTES]) {
  ft_text_buffer text = {letter, FRAME_LETTER_BYTES, 0};
  qx_frame_label_write_letters((uint32_t)(place_from_1 - 1), &text);
}

static int32_t read_place_from_its_letters(const char** at) {
  int32_t place = 0;
  while(is_letter(**at) && place <= QX_CLI_FRAMES_MAX) {
    char upper = (char)(**at >= 'a' ? **at - 'a' + 'A' : **at);
    place = place * LETTERS_IN_THE_ALPHABET + (upper - 'A' + 1);
    (*at)++;
  }
  return place;
}

static int32_t read_place_on_the_strip(const char** at, int32_t* number,
                                       ft_err* error) {
  const char* given = *at;
  long value = 0;
  if(is_letter(**at)) {
    value = read_place_from_its_letters(at);
  } else if(is_digit(**at)) {
    char* end = NULL;
    value = strtol(*at, &end, DECIMAL_BASE);
    *at = end;
  } else {
    return ft_fail(
      error, "--frames: a letter, a place from 1, a range A-D or 1-4, or all");
  }
  if(value < 1 || value > QX_CLI_FRAMES_MAX) {
    return ft_fail(error, "--frames: %.*s is no frame", (int)(*at - given),
                   given);
  }
  *number = (int32_t)value;
  return 0;
}

static int32_t pick(int32_t picked[QX_CLI_FRAMES_MAX], uint32_t* count,
                    int32_t number, ft_err* error) {
  for(uint32_t index = 0; index < *count; index++) {
    if(picked[index] == number) return 0;
  }
  if(*count >= QX_CLI_FRAMES_MAX) return ft_fail(error, "--frames: too many");
  picked[(*count)++] = number;
  return 0;
}

int32_t qx_cli_frames_parse_choice(const char* text, bool* is_all,
                                   int32_t picked[QX_CLI_FRAMES_MAX],
                                   uint32_t* picked_count, ft_err* error) {
  *picked_count = 0;
  *is_all = text == NULL || strcmp(text, ALL_FRAMES) == 0;
  if(*is_all) return 0;
  const char* at = text;
  for(;;) {
    int32_t first = 0;
    int32_t last = 0;
    if(read_place_on_the_strip(&at, &first, error) != 0) return -1;
    last = first;
    if(*at == '-') {
      at++;
      if(read_place_on_the_strip(&at, &last, error) != 0) return -1;
      if(last < first) return ft_fail(error, "--frames: %d-%d", first, last);
    }
    for(int32_t number = first; number <= last; number++) {
      if(pick(picked, picked_count, number, error) != 0) return -1;
    }
    if(*at == '\0') return 0;
    if(*at != ',') return ft_fail(error, "--frames: %s", text);
    at++;
  }
}

static void write_number_list(const int32_t* numbers, uint32_t count,
                              ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(uint32_t index = 0; index < count; index++) {
    ft_append_format(out, "%s%d", index > 0 ? "," : "", (int)numbers[index]);
  }
  ft_append_text(out, "]");
}

void qx_cli_frames_write_decisions(const qx_cli_frames* frames,
                                   ft_text_buffer* out) {
  ft_append_text(out, "{");
  for(uint32_t index = 0; index < frames->chosen_count; index++) {
    ft_append_format(out, "%s\"%d\":\"confirmed\"", index > 0 ? "," : "",
                     (int)frames->chosen[index]);
  }
  ft_append_text(out, "}");
}

static void write_fastest(const qx_cli_frames* frames, ft_text_buffer* out) {
  const bool is_fast = frames->is_fastest || frames->scan_ppi == 1220;
  ft_append_text(out, "{");
  for(uint32_t index = 0; is_fast && index < frames->count; index++) {
    ft_append_format(out, "%s\"%d\":true", index > 0 ? "," : "",
                     (int)frames->numbers[index]);
  }
  ft_append_text(out, "}");
}

void qx_cli_frames_write_plan_spec(const qx_cli_frames_plan* plan,
                                   ft_text_buffer* out) {
  const qx_cli_frames* frames = plan->frames;
  ft_append_text(out, "{\"planned\":");
  write_number_list(plan->planned, plan->planned_count, out);
  ft_append_format(out, ",\"some\":%d", plan->is_empty_without_sizes ? 1 : 0);
  if(plan->has_decision) {
    ft_append_text(out, ",\"decision\":");
    qx_cli_frames_write_decisions(frames, out);
  }
  ft_append_text(out, ",\"ppi\":{},\"scan_ppi\":");
  qx_json_write_js_number(frames->scan_ppi, out);
  ft_append_text(out, ",\"px\":[[");
  qx_json_write_js_number(frames->scan_ppi, out);
  ft_append_text(out, ",");
  qx_json_write_js_number(frames->scan_px, out);
  ft_append_format(out,
                   "]],\"focus_probe_on\":%d,"
                   "\"fastest\":",
                   frames->is_probe_on ? 1 : 0);
  write_fastest(frames, out);
  ft_append_text(out, "}");
}

static int32_t write_preview_facts(const void* context, ft_text_buffer* out,
                                   ft_err* error) {
  (void)error;
  const qx_cli_scan_file* scan = context;
  ft_append_text(out, "{\"scan\":");
  qx_json_write(scan->scan, out);
  ft_append_text(out, ",\"id\":");
  qx_json_write_string(scan->place.id, out);
  ft_append_text(out, ",\"preview_file\":");
  qx_json_write_string(scan->place.preview_file, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t write_bytes_into_the_scan(const qx_cli_scan_file* scan,
                                         const char* inside_the_scan,
                                         const uint8_t* bytes, size_t length,
                                         ft_err* error) {
  char path[QX_CLI_LIBRARY_PATH_BYTES];
  if(qx_cli_library_scan_file_path(scan->library_folder, &scan->place,
                                   inside_the_scan, path, error) != 0) {
    return -1;
  }
  FILE* file = fopen(path, "wb");
  if(file == NULL) {
    return ft_fail(error, "library: %s: %s", inside_the_scan, strerror(errno));
  }
  bool is_written = fwrite(bytes, 1, length, file) == length;
  if(fclose(file) != 0) is_written = false;
  if(is_written == false) {
    remove(path);
    return ft_fail(error, "library: %s: not written", inside_the_scan);
  }
  return 0;
}

static int32_t make_preview_dng(ftw* engine, const qx_json* preview,
                                ft_err* error) {
  char* words = qx_json_to_text(qx_json_get(preview, "words"));
  if(words == NULL) return ft_fail(error, "out of memory");
  int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS];
  qx_cli_engine_local_clock(clock);
  int status = ftw_dng_text(engine, words, strlen(words), clock,
                            QX_CLI_ENGINE_CLOCK_PARTS);
  free(words);
  qx_json* text = qx_cli_engine_json_answer(engine, status, "DNG words", error);
  if(text == NULL) return -1;
  const qx_json* description = qx_json_get(text, "description");
  const qx_json* date = qx_json_get(text, "date");
  status = ftw_preview_dng(
    engine, description != NULL ? description->string : NULL,
    description != NULL ? description->string_length : 0,
    date != NULL ? date->string : NULL, date != NULL ? date->string_length : 0);
  qx_json_free(text);
  if(status < 0) return ft_fail(error, "%s", ftw_error(engine));
  return 0;
}

static int32_t write_the_strip_preview(ftw* engine, qx_cli_scan_file* scan,
                                       ft_err* error) {
  qx_json* preview =
    qx_cli_engine_rule(engine, "proxy", write_preview_facts, scan, error);
  if(preview == NULL) return -1;
  const qx_json* file = qx_json_get(preview, "file");
  const qx_json* named = qx_json_get(preview, "proxy");
  char inside[QX_CLI_LIBRARY_PATH_BYTES];
  snprintf(inside, sizeof inside, "raw/%s",
           file != NULL && file->type == QX_JSON_STRING ? file->string : "");
  int32_t result = make_preview_dng(engine, preview, error);
  if(result == 0) {
    result = write_bytes_into_the_scan(scan, inside, ftw_out(engine),
                                       ftw_out_len(engine), error);
    ftw_out_release(engine);
  }
  if(result == 0)
    result = qx_cli_scan_file_set_json(scan, "proxy", named, error);
  if(result == 0) result = qx_cli_scan_file_save(scan, error);
  if(result != 0) {
    ft_fail(error, "%s: %s",
            named != NULL && named->type == QX_JSON_STRING
              ? named->string
              : "the strip's preview",
            error->message);
  }
  qx_json_free(preview);
  return result;
}

static char* read_job_file(const char* path, ft_err* error) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    ft_fail(error, "--job %s: %s", path, strerror(errno));
    return NULL;
  }
  char* text = malloc(JOB_FILE_BYTES_MAX + 1);
  size_t length =
    text != NULL ? fread(text, 1, JOB_FILE_BYTES_MAX + 1, file) : 0;
  fclose(file);
  if(text == NULL || length > JOB_FILE_BYTES_MAX) {
    free(text);
    ft_fail(error, "--job %s: too long", path);
    return NULL;
  }
  text[length] = '\0';
  return text;
}

static int32_t set_the_given_job(ftw* engine, const char* path, ft_err* error) {
  char* text = read_job_file(path, error);
  if(text == NULL) return -1;
  int status = ftw_frames_set(engine, text, strlen(text));
  free(text);
  if(status < 0) return ft_fail(error, "--job %s: %s", path, ftw_error(engine));
  return 0;
}

static int32_t read_frame_numbers(ftw* engine, const char* meta,
                                  qx_cli_frames* frames, ft_err* error) {
  qx_json* job = qx_cli_engine_json_answer(
    engine, ftw_job_json(engine, meta, strlen(meta)), "job", error);
  if(job == NULL) return -1;
  const qx_json* list = qx_json_get(job, "frames");
  frames->count = 0;
  for(const qx_json* frame = list != NULL ? list->first : NULL;
      frame != NULL && frames->count < QX_CLI_FRAMES_MAX; frame = frame->next) {
    const qx_json* n = qx_json_get(frame, "n");
    if(n != NULL && n->type == QX_JSON_NUMBER) {
      frames->numbers[frames->count++] = (int32_t)n->number;
    }
  }
  qx_json_free(job);
  return 0;
}

static int32_t read_scan_px(ftw* engine, qx_cli_frames* frames, ft_err* error) {
  qx_json* sizes = qx_cli_engine_json_answer(
    engine, ftw_resolutions(engine, &frames->scan_ppi, 1, NULL, 0),
    "resolutions", error);
  if(sizes == NULL) return -1;
  const qx_json* px = qx_json_get(sizes->first, "px");
  frames->scan_px = px != NULL && px->type == QX_JSON_NUMBER ? px->number : 0;
  qx_json_free(sizes);
  return 0;
}

static bool is_found(const qx_cli_frames* frames, int32_t number) {
  for(uint32_t index = 0; index < frames->count; index++) {
    if(frames->numbers[index] == number) return true;
  }
  return false;
}

static int32_t write_table_call(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const table_call* call = context;
  ft_append_text(out, "{\"frames\":");
  write_number_list(call->frames->numbers, call->frames->count, out);
  ft_append_text(out,
                 ",\"dec\":{},\"landed\":[],\"rescan\":[],\"scanning\":[],"
                 "\"failed\":[],\"tasks\":[]}");
  return 0;
}

static int32_t check_each_can_be_confirmed(ftw* engine,
                                           const qx_cli_frames* frames,
                                           ft_err* error) {
  table_call call = {frames};
  qx_json* table =
    qx_cli_engine_queue(engine, "table", write_table_call, &call, error);
  if(table == NULL) return -1;
  const qx_json* decide = qx_json_get(table, "decide");
  int32_t result = 0;
  for(uint32_t index = 0; result == 0 && index < frames->chosen_count;
      index++) {
    char key[QX_JSON_JS_NUMBER_TEXT_BYTES];
    snprintf(key, sizeof key, "%d", (int)frames->chosen[index]);
    const qx_json* confirmed =
      qx_json_get(qx_json_get(decide, key), "confirmed");
    if(qx_json_string_is(confirmed, "set") == false) {
      char letter[FRAME_LETTER_BYTES];
      write_letter_of_place(frames->chosen[index], letter);
      result = ft_fail(error, "frame %s: %s", letter,
                       confirmed != NULL && confirmed->type == QX_JSON_STRING
                         ? confirmed->string
                         : "cannot be confirmed");
    }
  }
  qx_json_free(table);
  return result;
}

static int32_t choose_frames(ftw* engine, const qx_cli_frames_choice* choice,
                             qx_cli_frames* frames, ft_err* error) {
  bool is_all = false;
  int32_t picked[QX_CLI_FRAMES_MAX];
  uint32_t picked_count = 0;
  if(qx_cli_frames_parse_choice(choice->frames_or_null_for_all, &is_all, picked,
                                &picked_count, error) != 0) {
    return -1;
  }
  frames->chosen_count = 0;
  for(uint32_t index = 0; is_all && index < frames->count; index++) {
    frames->chosen[frames->chosen_count++] = frames->numbers[index];
  }
  for(uint32_t index = 0; is_all == false && index < picked_count; index++) {
    if(is_found(frames, picked[index]) == false) {
      char letter[FRAME_LETTER_BYTES];
      write_letter_of_place(picked[index], letter);
      return ft_fail(error, "--frames: the preview found no frame %s", letter);
    }
    frames->chosen[frames->chosen_count++] = picked[index];
  }
  if(frames->chosen_count == 0) return ft_fail(error, "no frame to scan");
  return check_each_can_be_confirmed(engine, frames, error);
}

static int32_t write_prune_change(const void* context, ft_text_buffer* out,
                                  ft_err* error) {
  (void)error;
  const qx_cli_frames* frames = context;
  ft_append_text(out, "{\"op\":\"prune\",\"keep\":");
  write_number_list(frames->numbers, frames->count, out);
  ft_append_text(out, "}");
  return 0;
}

static void write_print_map(const qx_json* state, const char* key,
                            ft_text_buffer* out) {
  ft_append_text(out, "{");
  bool is_first = true;
  for(const qx_json* frame = state != NULL ? state->first : NULL; frame != NULL;
      frame = frame->next) {
    const qx_json* n = qx_json_get(frame, "n");
    const qx_json* value = qx_json_get(frame, key);
    if(n == NULL || value == NULL) continue;
    ft_append_format(out, "%s\"%d\":", is_first ? "" : ",", (int)n->number);
    qx_json_write(value, out);
    is_first = false;
  }
  ft_append_text(out, "}");
}

void qx_cli_frames_write_print(const qx_json* print_state,
                               ft_text_buffer* out) {
  ft_append_text(out, "{\"name\":");
  write_print_map(print_state, "name", out);
  ft_append_text(out, ",\"cmyd\":");
  write_print_map(print_state, "cmyd", out);
  ft_append_text(out, ",\"tone\":");
  write_print_map(print_state, "tone", out);
  ft_append_text(out, ",\"rotate\":");
  write_print_map(print_state, "rot", out);
  ft_append_text(out, ",\"paper\":");
  write_print_map(print_state, "paper", out);
  ft_append_text(out, "}");
}

static void write_json_or_empty_object(const qx_json* value,
                                       ft_text_buffer* out) {
  if(qx_json_is_object(value)) {
    qx_json_write(value, out);
  } else {
    ft_append_text(out, "{}");
  }
}

static void write_dust_removal_on_for_the_chosen(const qx_cli_frames* frames,
                                                 ft_text_buffer* out) {
  ft_append_text(out, "{");
  for(uint32_t index = 0; index < frames->chosen_count; index++) {
    ft_append_format(out, "%s\"%d\":true", index > 0 ? "," : "",
                     (int)frames->chosen[index]);
  }
  ft_append_text(out, "}");
}

static int32_t write_sync_facts(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const sync_call* call = context;
  const qx_cli_frames* frames = call->frames;
  ft_append_text(out, "{\"frames\":");
  write_number_list(frames->numbers, frames->count, out);
  ft_append_text(out, ",\"decision\":");
  qx_cli_frames_write_decisions(frames, out);
  ft_append_text(out, ",\"scan_ppi\":");
  qx_json_write_js_number(frames->scan_ppi, out);
  ft_append_format(out,
                   ",\"ppi\":{},\"focus_probe_on\":%d,"
                   "\"fastest\":",
                   frames->is_probe_on ? 1 : 0);
  write_fastest(frames, out);
  ft_append_text(out, ",\"dust\":");
  if(frames->is_dust_removed) {
    write_dust_removal_on_for_the_chosen(frames, out);
  } else {
    write_json_or_empty_object(qx_json_get(call->decoded, "dust"), out);
  }
  ft_append_text(out, ",\"detail\":");
  write_json_or_empty_object(qx_json_get(call->decoded, "detail"), out);
  ft_append_text(out, ",\"print\":");
  qx_cli_frames_write_print(call->print_state, out);
  ft_append_text(out, ",\"film\":");
  qx_json_write(call->film, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t sync_the_frames(ftw* engine, qx_cli_scan_file* scan,
                               const qx_cli_frames* frames, ft_err* error) {
  qx_json* decoded = qx_cli_scan_file_decode(scan, error);
  if(decoded == NULL) return -1;
  qx_json* print_state = qx_cli_engine_json_answer(
    engine, ftw_print_state(engine), "print state", error);
  qx_json* film = print_state != NULL
                    ? qx_cli_engine_json_answer(engine, ftw_print_film(engine),
                                                "print film", error)
                    : NULL;
  int32_t result = -1;
  if(film != NULL) {
    sync_call call = {frames, decoded, print_state, film};
    qx_json* change =
      qx_cli_engine_rule(engine, "sync", write_sync_facts, &call, error);
    char* text = change != NULL ? qx_json_to_text(change) : NULL;
    if(text != NULL) {
      result =
        qx_cli_scan_file_change(scan, qx_cli_engine_write_text, text, error);
    }
    free(text);
    qx_json_free(change);
  }
  qx_json_free(decoded);
  qx_json_free(print_state);
  qx_json_free(film);
  return result;
}

static int32_t write_plan_of_every_frame(const void* context,
                                         ft_text_buffer* out, ft_err* error) {
  (void)error;
  const qx_cli_frames* frames = context;
  qx_cli_frames_plan plan = {frames, frames->numbers, frames->count, true,
                             true};
  qx_cli_frames_write_plan_spec(&plan, out);
  return 0;
}

static int32_t put_the_job(ftw* engine, qx_cli_scan_file* scan,
                           const qx_cli_frames* frames, ft_err* error) {
  char* spec = qx_write_into_new_text(write_plan_of_every_frame, frames, error);
  if(spec == NULL) return -1;
  int status = ftw_plan_frames(engine, spec, strlen(spec));
  free(spec);
  if(status < 0) return ft_fail(error, "job: %s", ftw_error(engine));
  char* job = qx_cli_engine_text_or_null(engine);
  if(job == NULL) return ft_fail(error, "out of memory");
  int32_t result = 0;
  if(job[0] == '\0') {
    result = ft_fail(error, "job: no frame planned");
  } else if(ftw_plan_load(engine, job, strlen(job)) < 0) {
    result = ft_fail(error, "job: %s", ftw_error(engine));
  } else {
    result = qx_cli_scan_file_set_text(scan, "job", job, error);
  }
  free(job);
  if(result == 0) {
    result = qx_cli_scan_file_change(scan, write_prune_change, frames, error);
  }
  return result;
}

static int32_t load_the_print(ftw* engine, qx_cli_scan_file* scan,
                              ft_err* error) {
  char* text = qx_cli_scan_file_text(scan);
  if(text == NULL) return ft_fail(error, "out of memory");
  int32_t status = qx_cli_engine_open_print(engine, text, error);
  free(text);
  return status;
}

int32_t qx_cli_frames_set_up(ftw* engine, qx_cli_scan_file* scan,
                             const char* meta,
                             const qx_cli_frames_choice* choice,
                             qx_cli_frames* frames, ft_err* error) {
  memset(frames, 0, sizeof *frames);
  frames->is_fastest = choice->is_fastest;
  frames->is_probe_on = choice->is_probe_on;
  frames->is_dust_removed = choice->is_dust_removed;
  frames->scan_ppi = choice->scan_ppi;
  if(write_the_strip_preview(engine, scan, error) != 0) return -1;
  if(choice->job_file_or_null != NULL &&
     set_the_given_job(engine, choice->job_file_or_null, error) != 0) {
    return -1;
  }
  if(read_frame_numbers(engine, meta, frames, error) != 0 ||
     read_scan_px(engine, frames, error) != 0 ||
     load_the_print(engine, scan, error) != 0 ||
     choose_frames(engine, choice, frames, error) != 0 ||
     put_the_job(engine, scan, frames, error) != 0) {
    return -1;
  }
  return sync_the_frames(engine, scan, frames, error);
}
