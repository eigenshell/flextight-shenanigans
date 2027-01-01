/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_writer.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ft_print_file.h"
#include "qx_cli_engine.h"
#include "qx_cli_numbers.h"
#include "qx_cli_preview.h"
#include "qx_cli_recipe.h"
#include "qx_cli_replay.h"
#include "qx_frame_label.h"
#include "qx_text.h"

#define INSIDE_THE_SCAN_BYTES \
  (QX_CLI_WRITER_BASE_BYTES + sizeof "out/thumbs/" ".jpg")
#define JPEG_WORDS_BYTES \
  (QX_CLI_WRITER_BASE_BYTES + sizeof ", out/" ".jpg and its thumb")
#define SAY_BYTES 512
#define HIGHEST_FRAME_NUMBER 99
#define FRAME_LETTER_BYTES 16
#define HEADER_WORD_BYTES QX_CLI_RECORD_WORD_BYTES

typedef struct frame_numbers {
  const int32_t* numbers;
  uint32_t count;
} frame_numbers;

typedef struct todo_call {
  frame_numbers frames;
  frame_numbers written;
} todo_call;

typedef struct stop_call {
  const qx_cli_writer* writer;
  bool is_open;
} stop_call;

typedef struct dng_words {
  const char* holder;
  const char* ppi;
  const char* bin;
  const char* scan;
  const char* emulsion;
  int32_t frame;
} dng_words;

typedef struct out_call {
  const char* base;
  const char* libft;
  const qx_json* film;
  char paper[FT_PRINT_ID_BYTES];
  int32_t cmyd[QX_CLI_RECIPE_NUMBERS_PER_LIST];
  int32_t tone[QX_CLI_RECIPE_NUMBERS_PER_LIST];
  int32_t rotate;
  const qx_json* detail;
} out_call;

typedef struct raw_change {
  int32_t n;
  int32_t number;
  const char* base;
  const qx_json* ended;
  uint32_t task;
  uint32_t boot;
} raw_change;

typedef struct frame_change {
  int32_t n;
  const char* why;
  const qx_json* out;
} frame_change;

typedef struct fail_call {
  const char* said;
  bool is_stop_pressed;
} fail_call;

typedef struct not_written_call {
  const qx_cli_writer* writer;
  const char* why;
} not_written_call;

static void say(qx_cli_writer* writer, int32_t number, bool is_bad,
                const char* format, ...) __attribute__((format(printf, 4, 5)));

static void say(qx_cli_writer* writer, int32_t number, bool is_bad,
                const char* format, ...) {
  char text[SAY_BYTES];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  if(writer->hooks.say != NULL) {
    writer->hooks.say(writer->hooks.context, number, text, is_bad);
  }
}

static void write_numbers(const frame_numbers* numbers, ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(uint32_t index = 0; index < numbers->count; index++) {
    ft_append_format(out, "%s%d", index > 0 ? "," : "",
                     (int)numbers->numbers[index]);
  }
  ft_append_text(out, "]");
}

static int32_t write_todo_call(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const todo_call* call = context;
  ft_append_text(out, "{\"frames\":");
  write_numbers(&call->frames, out);
  ft_append_text(out, ",\"written\":");
  write_numbers(&call->written, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t write_line_bytes(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const size_t* line_bytes = context;
  ft_append_format(out, "{\"line_bytes\":%lu}", (unsigned long)*line_bytes);
  return 0;
}

static bool is_sink_open(const qx_cli_writer_sink* sink) {
  return sink->handle > 0;
}

static void write_frames_now(const qx_cli_writer* writer, ft_text_buffer* out) {
  ft_append_text(out, "[");
  for(uint32_t index = 0; index < writer->frame_count; index++) {
    const qx_cli_writer_frame* frame = &writer->frames[index];
    ft_append_format(
      out, "%s{\"n\":%d,\"dng_done\":%d,\"done\":%d,\"dead\":%d}",
      index > 0 ? "," : "", (int)frame->n, frame->dng.is_done ? 1 : 0,
      frame->is_done ? 1 : 0, frame->is_dead ? 1 : 0);
  }
  ft_append_text(out, "]");
}

static int32_t write_end_call(const void* context, ft_text_buffer* out,
                              ft_err* error) {
  (void)error;
  ft_append_text(out, "{\"frames\":");
  write_frames_now(context, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t write_stop_call(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const stop_call* call = context;
  ft_append_format(out,
                   "{\"halted\":%s,\"open\":%s,\"frames_to_write\":%lu,"
                   "\"frames\":",
                   call->writer->is_halted ? "true" : "false",
                   call->is_open ? "true" : "false",
                   (unsigned long)call->writer->todo_count);
  write_frames_now(call->writer, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t write_fail_call(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const fail_call* call = context;
  ft_append_text(out, "{\"said\":");
  qx_json_write_string(call->said, out);
  ft_append_text(out, call->is_stop_pressed ? ",\"stop_pressed\":true}"
                                            : ",\"stop_pressed\":false}");
  return 0;
}

static int32_t write_not_written_call(const void* context, ft_text_buffer* out,
                                      ft_err* error) {
  (void)error;
  const not_written_call* call = context;
  const qx_cli_writer* writer = call->writer;
  frame_numbers todo = {writer->todo, writer->todo_count};
  frame_numbers frames = {writer->task.frames, writer->task.frame_count};
  ft_append_format(
    out, "{\"short\":%s,\"todo\":", writer->is_short ? "true" : "false");
  write_numbers(&todo, out);
  ft_append_text(out, ",\"begun\":[");
  for(uint32_t index = 0; index < writer->frame_count; index++) {
    ft_append_format(out, "%s%d", index > 0 ? "," : "",
                     (int)writer->frames[index].n);
  }
  ft_append_text(out, "],\"frames\":");
  write_numbers(&frames, out);
  ft_append_text(out, ",\"labels\":");
  qx_frame_label_write_all(writer->scan->scan, out);
  ft_append_text(out, ",\"why\":");
  qx_json_write_string(call->why, out);
  ft_append_text(out, "}");
  return 0;
}

static bool is_data_open(const qx_cli_writer* writer) {
  return writer->parts.is_ended == false && writer->parts.is_failed == false;
}

static void close_sink_file(qx_cli_writer_sink* sink) {
  if(sink->file == NULL) return;
  fclose(sink->file);
  sink->file = NULL;
}

static void abort_sink(qx_cli_writer* writer, qx_cli_writer_sink* sink,
                       int (*abort_handle)(ftw*, int)) {
  if(is_sink_open(sink)) abort_handle(writer->engine, sink->handle);
  sink->handle = 0;
  close_sink_file(sink);
  if(sink->has_a_file_not_yet_kept) {
    remove(sink->path);
    sink->has_a_file_not_yet_kept = false;
  }
}

static void let_go_of(qx_cli_writer* writer, qx_cli_writer_frame* frame) {
  abort_sink(writer, &frame->dng, ftw_dng_abort);
  if(frame->has_jpeg) abort_sink(writer, &frame->jpeg, ftw_jpeg_abort);
}

static int32_t write_frame_failed(const void* context, ft_text_buffer* out,
                                  ft_err* error) {
  (void)error;
  const frame_change* change = context;
  ft_append_format(out, "{\"op\":\"failed\",\"n\":%d,\"why\":", (int)change->n);
  qx_json_write_string(change->why, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t number_of_frame(const qx_cli_writer* writer, int32_t n) {
  return qx_cli_library_frame_number_or_0(writer->scan->scan, n);
}

static void say_number(qx_cli_writer* writer, const qx_cli_writer_frame* frame,
                       const char* does) {
  char letter[FRAME_LETTER_BYTES] = "";
  ft_text_buffer text = {letter, sizeof letter, 0};
  qx_frame_label_write_letter_of_n(writer->scan->scan, frame->n, &text);
  say(writer, 0, false, "frame %s %s number %d", letter, does,
      (int)frame->number);
}

static void record_frame_failed(qx_cli_writer* writer, int32_t n,
                                const char* why) {
  frame_change change = {n, why, NULL};
  ft_err error = {""};
  if(qx_cli_scan_file_change(writer->scan, write_frame_failed, &change,
                             &error) != 0) {
    say(writer, number_of_frame(writer, n), true, "%s", error.message);
  }
}

static void ask_to_stop_once_every_frame_failed(qx_cli_writer* writer) {
  stop_call call = {writer, is_data_open(writer)};
  ft_err error = {""};
  qx_json* answer = qx_cli_engine_writer(writer->engine, "stop",
                                         write_stop_call, &call, &error);
  bool is_stop = qx_json_is_js_truthy(qx_json_get(answer, "stop"));
  qx_json_free(answer);
  if(is_stop && writer->hooks.stop_task != NULL) {
    writer->hooks.stop_task(writer->hooks.context, writer->task.id);
  }
}

static void drop_frame(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                       const char* why) {
  if(frame->is_done || frame->is_dead) return;
  frame->is_dead = true;
  bool had_files = frame->dng.path[0] != '\0' || frame->jpeg.path[0] != '\0';
  let_go_of(writer, frame);
  if(had_files) record_frame_failed(writer, frame->n, why);
  say(writer, frame->number, true, "frame %d: %s%s", (int)frame->number, why,
      had_files ? ": nothing kept" : "");
  ask_to_stop_once_every_frame_failed(writer);
}

static void drop_jpeg(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                      const char* why) {
  qx_cli_writer_sink* jpeg = &frame->jpeg;
  if(frame->has_jpeg == false || jpeg->is_done || jpeg->is_dead) return;
  jpeg->is_dead = true;
  bool had_file = jpeg->has_a_file_not_yet_kept;
  abort_sink(writer, jpeg, ftw_jpeg_abort);
  if(had_file == false) return;
  char said[sizeof frame->why];
  snprintf(said, sizeof said, "JPEG: %s: out/%s.jpg not kept", why,
           frame->base);
  memcpy(frame->why, said, sizeof said);
}

static int32_t write_out_change(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const frame_change* change = context;
  ft_append_format(out, "{\"op\":\"out\",\"n\":%d,\"out\":", (int)change->n);
  qx_json_write(change->out, out);
  ft_append_text(out, "}");
  return 0;
}

static void finish_frame(qx_cli_writer* writer, qx_cli_writer_frame* frame) {
  if(frame->is_done) return;
  frame->is_done = true;
  bool is_out = frame->has_jpeg && frame->jpeg.is_done && frame->recipe;
  if(is_out) {
    frame_change change = {frame->n, NULL, frame->recipe};
    ft_err error = {""};
    if(qx_cli_scan_file_change(writer->scan, write_out_change, &change,
                               &error) != 0) {
      say(writer, frame->number, true, "%s", error.message);
    }
  }
  char jpeg[JPEG_WORDS_BYTES] = "";
  if(is_out) {
    snprintf(jpeg, sizeof jpeg, ", out/%s.jpg and its thumb", frame->base);
  }
  if(frame->is_jpeg_left_for_dust_removal && frame->why[0] == '\0') {
    snprintf(jpeg, sizeof jpeg,
             "; its JPEG follows from the DNG, with dust removal");
  }
  bool has_why = frame->why[0] != '\0';
  say(writer, frame->number, has_why, "wrote %s/raw/%s.dng%s%s%s",
      writer->scan->place.folder, frame->base, jpeg, has_why ? "; " : "",
      frame->why);
}

static int32_t open_sink(qx_cli_writer* writer, qx_cli_writer_sink* sink,
                         const char* inside_the_scan, ft_err* error) {
  if(qx_cli_library_scan_file_path(writer->scan->library_folder,
                                   &writer->scan->place, inside_the_scan,
                                   sink->path, error) != 0) {
    return -1;
  }
  sink->file = fopen(sink->path, "wb");
  if(sink->file == NULL) {
    return ft_fail(error, "library: %s: %s", inside_the_scan, strerror(errno));
  }
  sink->has_a_file_not_yet_kept = true;
  return 0;
}

static int32_t put_into_sink(qx_cli_writer_sink* sink, const uint8_t* bytes,
                             size_t length, ft_err* error) {
  if(length == 0) return 0;
  if(fwrite(bytes, 1, length, sink->file) != length) {
    return ft_fail(error, "library: %s: %s", sink->path, strerror(errno));
  }
  sink->bytes += length;
  return 0;
}

static int32_t close_sink(qx_cli_writer_sink* sink, ft_err* error) {
  FILE* file = sink->file;
  sink->file = NULL;
  if(fclose(file) != 0) {
    return ft_fail(error, "library: %s: %s", sink->path, strerror(errno));
  }
  return 0;
}

static bool is_file_there(const char* path, bool* is_empty) {
  struct stat seen;
  if(stat(path, &seen) != 0) return false;
  *is_empty = seen.st_size == 0;
  return true;
}

static bool is_base_taken(const qx_cli_writer* writer, const char* base,
                          bool with_jpeg) {
  static const char* const FORMATS[] = {"raw/%s.dng", "out/%s.jpg",
                                        "out/thumbs/%s.jpg"};
  size_t formats = with_jpeg ? sizeof FORMATS / sizeof FORMATS[0] : 1;
  bool is_taken = false;
  for(size_t index = 0; index < formats; index++) {
    char inside[INSIDE_THE_SCAN_BYTES];
    char path[QX_CLI_LIBRARY_PATH_BYTES];
    ft_err ignored = {""};
    snprintf(inside, sizeof inside, FORMATS[index], base);
    if(qx_cli_library_scan_file_path(writer->scan->library_folder,
                                     &writer->scan->place, inside, path,
                                     &ignored) != 0) {
      return true;
    }
    bool is_empty = false;
    if(is_file_there(path, &is_empty) == false) continue;
    if(is_empty) {
      remove(path);
      continue;
    }
    is_taken = true;
  }
  return is_taken;
}

static int32_t find_frame_base(qx_cli_writer* writer,
                               qx_cli_writer_frame* frame, ft_err* error) {
  const char* prefix = writer->scan->place.prefix;
  qx_json* names = qx_cli_engine_json_answer(
    writer->engine,
    ftw_frame_names(writer->engine, prefix, strlen(prefix), frame->number),
    "frame names", error);
  if(names == NULL) return -1;
  const qx_json* list = qx_json_get(names, "names");
  int32_t result = -1;
  for(const qx_json* name = list != NULL ? list->first : NULL; name != NULL;
      name = name->next) {
    if(name->type != QX_JSON_STRING ||
       name->string_length >= sizeof frame->base ||
       is_base_taken(writer, name->string, frame->has_jpeg)) {
      continue;
    }
    snprintf(frame->base, sizeof frame->base, "%s", name->string);
    result = 0;
    break;
  }
  if(result != 0) {
    const qx_json* full = qx_json_get(names, "full");
    ft_fail(error, "%s",
            full != NULL && full->type == QX_JSON_STRING ? full->string
                                                         : "library: full");
  }
  qx_json_free(names);
  return result;
}

static int32_t write_dng_words(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const dng_words* words = context;
  ft_append_text(out, "{\"holder\":");
  qx_json_write_string(words->holder, out);
  ft_append_text(out, ",\"ppi\":");
  qx_json_write_string(words->ppi, out);
  ft_append_text(out, ",\"bin\":");
  qx_json_write_string(words->bin, out);
  ft_append_text(out, ",\"scan\":");
  qx_json_write_string(words->scan, out);
  ft_append_text(out, ",\"emulsion\":");
  qx_json_write_string(words->emulsion, out);
  ft_append_format(out, ",\"frame\":%d}", (int)words->frame);
  return 0;
}

static qx_json* ask_dng_text(qx_cli_writer* writer, const qx_json* facts,
                             const qx_cli_part* window, int32_t number,
                             ft_err* error) {
  char ppi[HEADER_WORD_BYTES] = "";
  char bin[HEADER_WORD_BYTES] = "";
  qx_cli_record_header_word(window->header, window->header_length, "ppi", ppi);
  qx_cli_record_header_word(window->header, window->header_length, "bin", bin);
  const qx_json* holder = qx_json_get(facts, "holder");
  const qx_json* emulsion = qx_json_get(facts, "emulsion");
  dng_words words = {
    holder != NULL && holder->type == QX_JSON_STRING ? holder->string : "",
    ppi,
    bin,
    writer->scan->place.id,
    emulsion != NULL && emulsion->type == QX_JSON_STRING ? emulsion->string
                                                         : "",
    number};
  char* text = qx_write_into_new_text(write_dng_words, &words, error);
  if(text == NULL) return NULL;
  int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS];
  qx_cli_engine_local_clock(clock);
  int status = ftw_dng_text(writer->engine, text, strlen(text), clock,
                            QX_CLI_ENGINE_CLOCK_PARTS);
  free(text);
  return qx_cli_engine_json_answer(writer->engine, status, "DNG words", error);
}

static const char* text_or_empty(const qx_json* object, const char* key) {
  const qx_json* value = qx_json_get(object, key);
  return value != NULL && value->type == QX_JSON_STRING ? value->string : "";
}

static int32_t begin_dng(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                         const qx_json* facts, ft_err* error) {
  const qx_cli_part* window = qx_cli_parts_window_or_null(&writer->parts);
  const qx_cli_part* calibrated =
    qx_cli_parts_calibration_of(&writer->parts, window);
  qx_json* words = ask_dng_text(writer, facts, window, frame->number, error);
  if(words == NULL) return -1;
  const char* description = text_or_empty(words, "description");
  const char* date = text_or_empty(words, "date");
  int handle = ftw_dng_begin(
    writer->engine, frame->n,
    (const unsigned short*)(const void*)calibrated->cal, calibrated->cal_length,
    window->has_faul ? (const char*)window->faul : NULL, window->faul_length,
    writer->meta, strlen(writer->meta), description, strlen(description), date,
    strlen(date));
  qx_json_free(words);
  if(handle < 0) return ft_fail(error, "%s", ftw_error(writer->engine));
  frame->dng.handle = handle;
  char inside[INSIDE_THE_SCAN_BYTES];
  snprintf(inside, sizeof inside, "raw/%s.dng", frame->base);
  if(open_sink(writer, &frame->dng, inside, error) != 0) return -1;
  return put_into_sink(&frame->dng, ftw_out(writer->engine),
                       ftw_out_len(writer->engine), error);
}

static void write_four_numbers(
  const int32_t numbers[QX_CLI_RECIPE_NUMBERS_PER_LIST], ft_text_buffer* out) {
  ft_append_format(out, "[%d,%d,%d,%d]", (int)numbers[0], (int)numbers[1],
                   (int)numbers[2], (int)numbers[3]);
}

static int32_t write_out_call(const void* context, ft_text_buffer* out,
                              ft_err* error) {
  (void)error;
  const out_call* call = context;
  ft_append_text(out, "{\"base\":");
  qx_json_write_string(call->base, out);
  ft_append_text(out, ",\"libft\":");
  qx_json_write_string(call->libft, out);
  ft_append_text(out, ",\"emulsion\":");
  qx_json_write(qx_json_get(call->film, "emulsion"), out);
  ft_append_text(out, ",\"paper\":");
  qx_json_write_string(call->paper, out);
  ft_append_text(out, ",\"cmyd\":");
  write_four_numbers(call->cmyd, out);
  ft_append_text(out, ",\"tone\":");
  write_four_numbers(call->tone, out);
  ft_append_format(out, ",\"rotate\":%d,\"detail\":", (int)call->rotate);
  qx_json_write(call->detail, out);
  ft_append_text(out, "}");
  return 0;
}

typedef struct jpeg_facts {
  const qx_json* film;
  const char* libft;
  const qx_json* decoded;
} jpeg_facts;

static const qx_json* member_for_frame(const qx_json* object, int32_t n) {
  char key[QX_JSON_JS_NUMBER_TEXT_BYTES];
  snprintf(key, sizeof key, "%d", (int)n);
  return qx_json_get(object, key);
}

static int32_t ask_recipe(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                          const jpeg_facts* facts, const qx_json* detail,
                          ft_err* error) {
  out_call call = {frame->base, facts->libft, facts->film, "",
                   {0},         {0},          0,           detail};
  if(ftw_print_paper_of(writer->engine, frame->n) < 0) {
    return ft_fail(error, "print: %s", ftw_error(writer->engine));
  }
  snprintf(call.paper, sizeof call.paper, "%.*s",
           (int)ftw_out_len(writer->engine),
           (const char*)ftw_out(writer->engine));
  if(ftw_print_get(writer->engine, frame->n, (int*)call.cmyd) < 0 ||
     ftw_print_get_tone(writer->engine, frame->n, (int*)call.tone) < 0) {
    return ft_fail(error, "print: %s", ftw_error(writer->engine));
  }
  int rotate = ftw_print_rotation(writer->engine, frame->n);
  if(rotate < 0) return ft_fail(error, "print: %s", ftw_error(writer->engine));
  call.rotate = rotate;
  char* text = qx_write_into_new_text(write_out_call, &call, error);
  if(text == NULL) return -1;
  int status = ftw_scan_out(writer->engine, text, strlen(text));
  free(text);
  frame->recipe =
    qx_cli_engine_json_answer(writer->engine, status, "scan out", error);
  return frame->recipe != NULL ? 0 : -1;
}

static int32_t begin_jpeg(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                          const jpeg_facts* facts, ft_err* error) {
  const qx_json* detail =
    member_for_frame(qx_json_get(facts->decoded, "detail"), frame->n);
  if(qx_json_is_object(detail) == false) {
    return ft_fail(error, "frame %d: no detail in %s", (int)frame->number,
                   writer->scan->place.record);
  }
  if(ask_recipe(writer, frame, facts, detail, error) != 0) return -1;
  const qx_json* sensor = qx_json_get(detail, "nr_sensor");
  const qx_json* chroma = qx_json_get(detail, "nr_chroma");
  if(ftw_detail(writer->engine, frame->n, sensor != NULL ? sensor->number : 0,
                chroma != NULL ? chroma->number : 0) < 0) {
    return ft_fail(error, "%s", ftw_error(writer->engine));
  }
  const qx_cli_part* window = qx_cli_parts_window_or_null(&writer->parts);
  const qx_cli_part* calibrated =
    qx_cli_parts_calibration_of(&writer->parts, window);
  int handle = ftw_jpeg_begin(
    writer->engine, frame->n,
    (const unsigned short*)(const void*)calibrated->cal, calibrated->cal_length,
    window->has_faul ? (const char*)window->faul : NULL, window->faul_length,
    writer->meta, strlen(writer->meta), ftw_thumb_long_side_px());
  if(handle < 0) return ft_fail(error, "%s", ftw_error(writer->engine));
  frame->jpeg.handle = handle;
  char inside[INSIDE_THE_SCAN_BYTES];
  snprintf(inside, sizeof inside, "out/%s.jpg", frame->base);
  if(open_sink(writer, &frame->jpeg, inside, error) != 0) return -1;
  return put_into_sink(&frame->jpeg, ftw_out(writer->engine),
                       ftw_out_len(writer->engine), error);
}

static int32_t ask_todo(qx_cli_writer* writer, ft_err* error) {
  todo_call call = {{writer->todo, writer->todo_count},
                    {writer->task.written, writer->task.written_count}};
  qx_json* todo =
    qx_cli_engine_writer(writer->engine, "todo", write_todo_call, &call, error);
  if(todo == NULL) return -1;
  writer->todo_count = 0;
  for(const qx_json* n = todo->first; n != NULL; n = n->next) {
    if(n->type != QX_JSON_NUMBER ||
       writer->todo_count >= QX_CLI_WRITER_FRAMES_MAX) {
      continue;
    }
    writer->todo[writer->todo_count++] = (int32_t)n->number;
  }
  qx_json_free(todo);
  return 0;
}

static int32_t ask_chunk(qx_cli_writer* writer, ft_err* error) {
  size_t line_bytes = writer->parts.window_line_bytes;
  qx_json* chunk = qx_cli_engine_writer(writer->engine, "chunk",
                                        write_line_bytes, &line_bytes, error);
  if(chunk == NULL) return -1;
  const qx_json* bytes = qx_json_get(chunk, "bytes");
  writer->chunk_bytes =
    bytes != NULL && bytes->type == QX_JSON_NUMBER ? (size_t)bytes->number : 0;
  qx_json_free(chunk);
  if(writer->chunk_bytes == 0) return ft_fail(error, "writer: no chunk size");
  return 0;
}

static int32_t make_meta(qx_cli_writer* writer, const qx_cli_part* window,
                         ft_err* error) {
  char* header =
    qx_cli_preview_header_or_standard(writer->engine, window->header, error);
  if(header == NULL) return -1;
  size_t header_length = strlen(header);
  size_t keys_length = strlen(writer->task.keys);
  writer->meta = malloc(header_length + keys_length + 1);
  if(writer->meta == NULL) {
    free(header);
    return ft_fail(error, "out of memory");
  }
  memcpy(writer->meta, header, header_length);
  memcpy(writer->meta + header_length, writer->task.keys, keys_length + 1);
  free(header);
  return 0;
}

static int32_t read_jpeg_facts(qx_cli_writer* writer, jpeg_facts* facts,
                               qx_json** film, char** libft, ft_err* error) {
  *film = qx_cli_engine_json_answer(
    writer->engine, ftw_print_film(writer->engine), "print film", error);
  if(*film == NULL) return -1;
  if(ftw_version(writer->engine) < 0) {
    return ft_fail(error, "%s", ftw_error(writer->engine));
  }
  *libft = qx_cli_engine_text_or_null(writer->engine);
  if(*libft == NULL) return ft_fail(error, "out of memory");
  facts->film = *film;
  facts->libft = *libft;
  return 0;
}

static int32_t begin_each_frame(qx_cli_writer* writer, const qx_json* facts,
                                const jpeg_facts* jpeg, ft_err* error) {
  bool is_jpeg = qx_json_is_js_truthy(qx_json_get(writer->scan->scan, "jpeg"));
  const qx_json* dust = qx_json_get(jpeg->decoded, "dust");
  bool had_a_number[QX_CLI_WRITER_FRAMES_MAX];
  for(uint32_t index = 0; index < writer->todo_count; index++) {
    had_a_number[index] = number_of_frame(writer, writer->todo[index]) != 0;
  }
  if(qx_cli_numbers_save_before_the_files(writer->scan, writer->todo,
                                          writer->todo_count, error) != 0) {
    return -1;
  }
  for(uint32_t index = 0; index < writer->todo_count; index++) {
    if(writer->is_dead) return 0;
    qx_cli_writer_frame* frame = &writer->frames[writer->frame_count++];
    memset(frame, 0, sizeof *frame);
    frame->n = writer->todo[index];
    frame->number = number_of_frame(writer, frame->n);
    frame->is_numbered_by_this_writer = had_a_number[index] == false;
    if(frame->is_numbered_by_this_writer) say_number(writer, frame, "gets");
    bool is_dusted = qx_json_is_js_truthy(member_for_frame(dust, frame->n));
    frame->has_jpeg = is_jpeg && is_dusted == false;
    frame->is_jpeg_left_for_dust_removal = is_jpeg && is_dusted;
    if(find_frame_base(writer, frame, error) != 0 ||
       begin_dng(writer, frame, facts, error) != 0) {
      return -1;
    }
    if(frame->has_jpeg && begin_jpeg(writer, frame, jpeg, error) != 0) {
      return -1;
    }
    say(writer, frame->number, false, "writing %s/raw/%s.dng",
        writer->scan->place.folder, frame->base);
  }
  return 0;
}

static int32_t begin_writing(qx_cli_writer* writer, ft_err* error) {
  writer->is_begun = true;
  const qx_cli_part* window = qx_cli_parts_window_or_null(&writer->parts);
  if(window == NULL ||
     qx_cli_parts_calibration_of(&writer->parts, window)->cal_length == 0) {
    return ft_fail(error, "no calibration before the image");
  }
  if(ask_chunk(writer, error) != 0 ||
     make_meta(writer, window, error) != 0 ||
     ask_todo(writer, error) != 0) {
    return -1;
  }
  qx_json* facts = qx_cli_scan_file_facts(writer->scan, error);
  qx_json* decoded =
    facts != NULL ? qx_cli_scan_file_decode(writer->scan, error) : NULL;
  qx_json* film = NULL;
  char* libft = NULL;
  jpeg_facts jpeg = {NULL, NULL, decoded};
  int32_t result = decoded != NULL ? 0 : -1;
  if(result == 0) result = read_jpeg_facts(writer, &jpeg, &film, &libft, error);
  if(result == 0) result = begin_each_frame(writer, facts, &jpeg, error);
  qx_json_free(facts);
  qx_json_free(decoded);
  qx_json_free(film);
  free(libft);
  return result;
}

static int32_t write_raw_change(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const raw_change* change = context;
  ft_append_format(out, "{\"op\":\"raw\",\"n\":%d,\"number\":%d,\"base\":",
                   (int)change->n, (int)change->number);
  qx_json_write_string(change->base, out);
  static const char* const KEYS[] = {"bytes", "sha256", "columns", "rows"};
  for(size_t index = 0; index < sizeof KEYS / sizeof KEYS[0]; index++) {
    const qx_json* value = qx_json_get(change->ended, KEYS[index]);
    if(value == NULL) continue;
    ft_append_format(out, ",\"%s\":", KEYS[index]);
    qx_json_write(value, out);
  }
  ft_append_format(out, ",\"task\":%lu,\"boot\":%lu}",
                   (unsigned long)change->task, (unsigned long)change->boot);
  return 0;
}

static int32_t close_dng(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                         ft_err* error) {
  int handle = frame->dng.handle;
  frame->dng.handle = 0;
  qx_json* ended = qx_cli_engine_json_answer(
    writer->engine, ftw_dng_end(writer->engine, handle), "DNG", error);
  if(ended == NULL) return -1;
  const qx_json* bytes = qx_json_get(ended, "bytes");
  double engine_bytes =
    bytes != NULL && bytes->type == QX_JSON_NUMBER ? bytes->number : -1;
  int32_t result = 0;
  if(engine_bytes != (double)frame->dng.bytes) {
    result =
      ft_fail(error, "library: %s.dng: %lu bytes written, the engine gave %.0f",
              frame->base, (unsigned long)frame->dng.bytes, engine_bytes);
  }
  if(result == 0) result = close_sink(&frame->dng, error);
  if(result == 0) {
    frame->dng.is_done = true;
    raw_change change = {frame->n, frame->number,   frame->base,
                         ended,    writer->task.id, writer->task.boot};
    result =
      qx_cli_scan_file_change(writer->scan, write_raw_change, &change, error);
  }
  if(result == 0) frame->dng.has_a_file_not_yet_kept = false;
  qx_json_free(ended);
  if(result == 0 && writer->hooks.file_written != NULL) {
    char inside[INSIDE_THE_SCAN_BYTES];
    snprintf(inside, sizeof inside, "raw/%s.dng", frame->base);
    writer->hooks.file_written(writer->hooks.context,
                               writer->scan->place.folder, inside);
  }
  return result;
}

static int32_t write_thumb(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                           const uint8_t* thumb, size_t thumb_bytes,
                           ft_err* error) {
  if(thumb_bytes == 0) return ft_fail(error, "the engine made none");
  qx_cli_writer_sink sink;
  memset(&sink, 0, sizeof sink);
  char inside[INSIDE_THE_SCAN_BYTES];
  snprintf(inside, sizeof inside, "out/thumbs/%s.jpg", frame->base);
  if(open_sink(writer, &sink, inside, error) != 0) return -1;
  if(put_into_sink(&sink, thumb, thumb_bytes, error) != 0) {
    close_sink_file(&sink);
    remove(sink.path);
    return -1;
  }
  if(close_sink(&sink, error) != 0) {
    remove(sink.path);
    return -1;
  }
  return 0;
}

static void say_files_written(qx_cli_writer* writer,
                              const qx_cli_writer_frame* frame) {
  if(writer->hooks.file_written == NULL) return;
  static const char* const FORMATS[] = {"out/%s.jpg", "out/thumbs/%s.jpg"};
  for(size_t index = 0; index < sizeof FORMATS / sizeof FORMATS[0]; index++) {
    char inside[INSIDE_THE_SCAN_BYTES];
    snprintf(inside, sizeof inside, FORMATS[index], frame->base);
    writer->hooks.file_written(writer->hooks.context,
                               writer->scan->place.folder, inside);
  }
}

static int32_t close_jpeg(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                          ft_err* error) {
  qx_cli_writer_sink* jpeg = &frame->jpeg;
  int handle = jpeg->handle;
  jpeg->handle = 0;
  int tail_bytes = ftw_jpeg_end(writer->engine, handle);
  if(tail_bytes < 0) return ft_fail(error, "%s", ftw_error(writer->engine));
  const uint8_t* out = ftw_out(writer->engine);
  size_t out_bytes = ftw_out_len(writer->engine);
  if(put_into_sink(jpeg, out, (size_t)tail_bytes, error) != 0 ||
     close_sink(jpeg, error) != 0) {
    return -1;
  }
  jpeg->is_done = true;
  ft_err thumb_error = {""};
  if(write_thumb(writer, frame, out + tail_bytes,
                 out_bytes - (size_t)tail_bytes, &thumb_error) != 0) {
    remove(jpeg->path);
    jpeg->has_a_file_not_yet_kept = false;
    jpeg->is_done = false;
    jpeg->is_dead = true;
    snprintf(frame->why, sizeof frame->why, "thumb: %s: out/%s.jpg not kept",
             thumb_error.message, frame->base);
    return 0;
  }
  jpeg->has_a_file_not_yet_kept = false;
  say_files_written(writer, frame);
  return 0;
}

static void feed_frame(qx_cli_writer* writer, qx_cli_writer_frame* frame,
                       const uint8_t* lines, size_t length) {
  ft_err error = {""};
  if(is_sink_open(&frame->dng)) {
    int left = ftw_dng_lines(writer->engine, frame->dng.handle,
                             (const unsigned short*)(const void*)lines, length);
    int32_t result = left < 0
                       ? ft_fail(&error, "%s", ftw_error(writer->engine))
                       : put_into_sink(&frame->dng, ftw_out(writer->engine),
                                       ftw_out_len(writer->engine), &error);
    if(result == 0 && left == 0) result = close_dng(writer, frame, &error);
    if(result != 0) {
      drop_frame(writer, frame, error.message);
      return;
    }
  }
  if(frame->has_jpeg && is_sink_open(&frame->jpeg)) {
    int left =
      ftw_jpeg_lines(writer->engine, frame->jpeg.handle,
                     (const unsigned short*)(const void*)lines, length);
    int32_t result = left < 0
                       ? ft_fail(&error, "%s", ftw_error(writer->engine))
                       : put_into_sink(&frame->jpeg, ftw_out(writer->engine),
                                       ftw_out_len(writer->engine), &error);
    if(result == 0 && left == 0) result = close_jpeg(writer, frame, &error);
    if(result != 0) drop_jpeg(writer, frame, error.message);
  }
  bool is_jpeg_open = frame->has_jpeg && is_sink_open(&frame->jpeg);
  if(frame->dng.is_done && is_jpeg_open == false) finish_frame(writer, frame);
}

static void feed(qx_cli_writer* writer, const uint8_t* lines, size_t length) {
  for(uint32_t index = 0; index < writer->frame_count; index++) {
    qx_cli_writer_frame* frame = &writer->frames[index];
    bool is_open = is_sink_open(&frame->dng) ||
                   (frame->has_jpeg && is_sink_open(&frame->jpeg));
    if(frame->is_dead || is_open == false) continue;
    feed_frame(writer, frame, lines, length);
  }
}

static void give_back_the_numbers_of_nothing_kept(qx_cli_writer* writer) {
  for(int32_t number = HIGHEST_FRAME_NUMBER; number > 0; number--) {
    for(uint32_t index = 0; index < writer->frame_count; index++) {
      const qx_cli_writer_frame* frame = &writer->frames[index];
      if(frame->number != number ||
         frame->is_done ||
         frame->is_numbered_by_this_writer == false) {
        continue;
      }
      bool is_given_back = false;
      ft_err error = {""};
      if(qx_cli_numbers_give_back_if_nothing_kept(
           writer->scan, frame->n, &is_given_back, &error) != 0) {
        say(writer, 0, true, "frame number %d not given back: %s", (int)number,
            error.message);
        return;
      }
      if(is_given_back) say_number(writer, frame, "gives back");
    }
  }
}

static void fail_writer(qx_cli_writer* writer, const char* why) {
  if(writer->is_dead) return;
  writer->is_dead = true;
  writer->is_finished = true;
  for(uint32_t index = 0; index < writer->frame_count; index++) {
    drop_frame(writer, &writer->frames[index], why);
  }
  give_back_the_numbers_of_nothing_kept(writer);
  not_written_call call = {writer, why};
  ft_err error = {""};
  qx_json* left = qx_cli_engine_writer(writer->engine, "not_written",
                                       write_not_written_call, &call, &error);
  if(left == NULL) {
    say(writer, 0, true, "writer: %s", error.message);
    return;
  }
  const qx_json* failed = qx_json_get(left, "failed");
  for(const qx_json* n = failed != NULL ? failed->first : NULL; n != NULL;
      n = n->next) {
    if(n->type == QX_JSON_NUMBER) {
      record_frame_failed(writer, (int32_t)n->number, why);
    }
  }
  const char* words = text_or_empty(left, "say");
  if(words[0] != '\0') say(writer, 0, true, "%s", words);
  qx_json_free(left);
}

static void feed_whole_chunks(qx_cli_writer* writer, bool is_last) {
  qx_cli_parts* parts = &writer->parts;
  size_t chunk = writer->chunk_bytes;
  size_t at = 0;
  while(writer->is_dead == false && parts->window_lines_length - at >= chunk) {
    feed(writer, parts->window_lines + at, chunk);
    at += chunk;
  }
  size_t left = parts->window_lines_length - at;
  if(is_last && writer->is_dead == false && left > 0) {
    feed(writer, parts->window_lines + at, left);
    at += left;
  }
  memmove(parts->window_lines, parts->window_lines + at,
          parts->window_lines_length - at);
  parts->window_lines_length -= at;
}

static void end_writing(qx_cli_writer* writer) {
  if(writer->is_dead) return;
  ft_err error = {""};
  qx_json* acts =
    qx_cli_engine_writer(writer->engine, "end", write_end_call, writer, &error);
  if(acts == NULL) {
    fail_writer(writer, error.message);
    return;
  }
  writer->is_dead = true;
  uint32_t index = 0;
  for(const qx_json* act = acts->first;
      act != NULL && index < writer->frame_count; act = act->next, index++) {
    qx_cli_writer_frame* frame = &writer->frames[index];
    const qx_json* what = qx_json_get(act, "act");
    const char* why = text_or_empty(act, "why");
    if(qx_json_string_is(what, "drop")) {
      drop_frame(writer, frame, why);
    } else if(qx_json_string_is(what, "keep_dng")) {
      drop_jpeg(writer, frame, why);
      finish_frame(writer, frame);
    }
  }
  qx_json_free(acts);
  give_back_the_numbers_of_nothing_kept(writer);
  writer->is_finished = true;
}

static void take_the_said_failure(qx_cli_writer* writer, const char* said) {
  fail_call call = {said,
                    writer->hooks.is_stop_pressed != NULL &&
                      writer->hooks.is_stop_pressed(writer->hooks.context)};
  writer->is_halted = true;
  qx_cli_parts_forget_window_lines(&writer->parts);
  ft_err error = {""};
  qx_json* fail = qx_cli_engine_writer(writer->engine, "fail", write_fail_call,
                                       &call, &error);
  if(fail == NULL) {
    fail_writer(writer, error.message);
    return;
  }
  writer->is_short = qx_json_is_js_truthy(qx_json_get(fail, "short"));
  char why[QX_CLI_WRITER_WHY_BYTES];
  snprintf(why, sizeof why, "%s", text_or_empty(fail, "why"));
  qx_json_free(fail);
  fail_writer(writer, why);
}

void qx_cli_writer_begin(qx_cli_writer* writer, ftw* engine,
                         qx_cli_scan_file* scan, const qx_cli_writer_task* task,
                         const qx_cli_writer_hooks* hooks) {
  memset(writer, 0, sizeof *writer);
  writer->engine = engine;
  writer->scan = scan;
  writer->task = *task;
  writer->hooks = *hooks;
  qx_cli_parts_begin(&writer->parts, engine);
  for(uint32_t index = 0; index < task->frame_count; index++) {
    bool was_written = false;
    for(uint32_t at = 0; at < task->written_count; at++) {
      if(task->written[at] == task->frames[index]) was_written = true;
    }
    if(was_written == false)
      writer->todo[writer->todo_count++] = task->frames[index];
  }
}

void qx_cli_writer_take(qx_cli_writer* writer, const qx_cli_record* record) {
  if(writer->is_finished) return;
  ft_err error = {""};
  if(qx_cli_parts_record_needs_lines_fed_first(record) && writer->is_begun) {
    feed_whole_chunks(writer, record->type == QX_CLI_RECORD_END);
  }
  if(qx_cli_parts_take(&writer->parts, record, &error) != 0) {
    fail_writer(writer, error.message);
    return;
  }
  if(writer->parts.is_failed) {
    take_the_said_failure(writer, writer->parts.failed_why.message);
    return;
  }
  if(writer->parts.window_lines_length > 0 &&
     writer->is_begun == false &&
     writer->todo_count > 0) {
    if(begin_writing(writer, &error) != 0) {
      fail_writer(writer, error.message);
      return;
    }
  }
  if(writer->is_begun && writer->is_dead == false) {
    feed_whole_chunks(writer, writer->parts.is_ended);
  }
  if(writer->parts.is_ended) {
    if(writer->is_begun) {
      end_writing(writer);
    } else {
      writer->is_finished = true;
    }
  }
  if(writer->is_begun == false) {
    qx_cli_parts_forget_window_lines(&writer->parts);
  }
}

void qx_cli_writer_data_lost(qx_cli_writer* writer, const char* said) {
  if(writer->is_finished) return;
  take_the_said_failure(writer, said);
}

uint32_t qx_cli_writer_frames_done(const qx_cli_writer* writer,
                                   int32_t done[QX_CLI_WRITER_FRAMES_MAX]) {
  uint32_t count = 0;
  for(uint32_t index = 0; index < writer->frame_count; index++) {
    if(writer->frames[index].is_done) done[count++] = writer->frames[index].n;
  }
  return count;
}

uint32_t qx_cli_writer_frames_left_for_dust_removal(
  const qx_cli_writer* writer, int32_t left[QX_CLI_WRITER_FRAMES_MAX]) {
  uint32_t count = 0;
  for(uint32_t index = 0; index < writer->frame_count; index++) {
    const qx_cli_writer_frame* frame = &writer->frames[index];
    if(frame->is_done && frame->is_jpeg_left_for_dust_removal) {
      left[count++] = frame->n;
    }
  }
  return count;
}

void qx_cli_writer_free(qx_cli_writer* writer) {
  for(uint32_t index = 0; index < writer->frame_count; index++) {
    let_go_of(writer, &writer->frames[index]);
    qx_json_free(writer->frames[index].recipe);
    writer->frames[index].recipe = NULL;
  }
  qx_cli_parts_free(&writer->parts);
  free(writer->meta);
  writer->meta = NULL;
}

static qx_cli_replay_step take_into_the_writer(void* context,
                                               const qx_cli_record* record,
                                               ft_err* error) {
  (void)error;
  qx_cli_writer* writer = context;
  if(writer->hooks.saw_record != NULL) {
    writer->hooks.saw_record(writer->hooks.context, record);
  }
  qx_cli_writer_take(writer, record);
  return writer->is_finished ? QX_CLI_REPLAY_ENOUGH : QX_CLI_REPLAY_MORE;
}

void qx_cli_writer_write_spool(qx_cli_writer* writer,
                               qx_cli_spool* live_or_null, const char* path,
                               qx_cli_stop_flag* stop_or_null,
                               const ft_err* lost_or_null) {
  qx_cli_replay_source source = {live_or_null,         path, stop_or_null,
                                 take_into_the_writer, NULL, writer};
  ft_err error = {""};
  switch(qx_cli_replay(&source, &error)) {
    case QX_CLI_REPLAY_DONE:
      return;
    case QX_CLI_REPLAY_RAN_OUT:
      qx_cli_writer_data_lost(
        writer, lost_or_null != NULL && lost_or_null->message[0] != '\0'
                  ? lost_or_null->message
                  : "the data ended before the window's end");
      return;
    case QX_CLI_REPLAY_STOPPED:
      qx_cli_writer_data_lost(writer, "stopped");
      return;
    case QX_CLI_REPLAY_FAILED:
      qx_cli_writer_data_lost(writer, error.message);
      return;
  }
}

bool qx_cli_writer_is_whole(const qx_cli_writer* writer) {
  if(writer->is_finished == false) return false;
  for(uint32_t index = 0; index < writer->todo_count; index++) {
    bool is_done = false;
    for(uint32_t at = 0; at < writer->frame_count; at++) {
      const qx_cli_writer_frame* frame = &writer->frames[at];
      if(frame->n == writer->todo[index] && frame->is_done) is_done = true;
    }
    if(is_done == false) return false;
  }
  return true;
}
