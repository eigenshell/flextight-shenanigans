/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_render.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "qx_cli_develop.h"
#include "qx_cli_dust.h"
#include "qx_cli_engine.h"
#include "qx_cli_library.h"
#include "qx_cli_recipe.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_viewer.h"
#include "qx_text.h"

#define BEING_WRITTEN_SUFFIX ".tmp"
#define FOLDER_MODE 0755
#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES
#define WORDS_BYTES 512
#define RGB16_BYTES_PER_PIXEL 6

typedef struct staged_file {
  FILE* file;
  char path[PATH_BYTES];
  char being_written[PATH_BYTES + sizeof BEING_WRITTEN_SUFFIX];
} staged_file;

typedef struct render_layout {
  uint32_t rows;
  uint32_t columns;
  uint32_t row_bytes;
  uint64_t data_offset_bytes;
} render_layout;

typedef struct render_run {
  ftw* engine;
  ftw* render_engine;
  const char* library_folder;
  const qx_cli_place* place;
  int32_t frame;
  bool is_json;
  qx_cli_recipe_frame opened;
  render_layout layout;
  uint32_t band_rows;
  staged_file jpeg;
  staged_file thumb;
  char version[WORDS_BYTES];
  bool is_written;
  bool is_dusted;
  qx_cli_dust dust;
} render_run;

typedef struct out_change {
  int32_t frame;
  const qx_json* out;
} out_change;

typedef struct record_facts {
  const qx_json* read;
  int32_t frame;
  const qx_json* out;
  const render_layout* layout;
} record_facts;

static void tell(const render_run* run, const char* text, bool is_bad) {
  qx_cli_develop_tell(
    run->is_json,
    qx_cli_library_frame_number_or_0(run->opened.scan, run->frame), text,
    is_bad);
}

static int32_t scan_path(const render_run* run, const char* inside,
                         char path[PATH_BYTES], ft_err* error) {
  return qx_cli_library_scan_file_path(run->library_folder, run->place, inside,
                                       path, error);
}

static int32_t make_folder_unless_there(const char* path, ft_err* error) {
  struct stat seen;
  if(stat(path, &seen) == 0 && S_ISDIR(seen.st_mode)) return 0;
  if(mkdir(path, FOLDER_MODE) == 0) return 0;
  return ft_fail(error, "%s: %s", path, strerror(errno));
}

static int32_t read_the_layout(render_run* run, ft_err* error) {
  qx_json* fields = qx_cli_recipe_fields(run->render_engine, error);
  if(fields == NULL) return ft_fail(error, "render: %s", error->message);
  run->layout.rows = (uint32_t)qx_cli_recipe_number_or_nan(fields, "rows");
  run->layout.columns =
    (uint32_t)qx_cli_recipe_number_or_nan(fields, "columns");
  run->layout.row_bytes =
    (uint32_t)qx_cli_recipe_number_or_nan(fields, "row_bytes");
  run->layout.data_offset_bytes =
    (uint64_t)qx_cli_recipe_number_or_nan(fields, "data");
  qx_json_free(fields);
  if(run->layout.row_bytes == 0) {
    return ft_fail(error, "render: the engine gave no row size");
  }
  return 0;
}

static int32_t begin_the_render(render_run* run, ft_err* error) {
  run->render_engine = ftw_new();
  if(run->render_engine == NULL) {
    return ft_fail(error, "out of memory for the engine");
  }
  qx_cli_recipe recipe;
  qx_cli_recipe_of_the_frame(run->opened.scan, run->opened.entry, &recipe);
  if(qx_cli_recipe_set(run->render_engine, run->frame, &recipe, error) != 0)
    return -1;
  size_t head_bytes = 0;
  uint8_t* head = qx_cli_recipe_read_head(&run->opened, &head_bytes, error);
  if(head == NULL) return -1;
  int status =
    ftw_render_begin(run->render_engine, run->frame, head, head_bytes,
                     (size_t)run->opened.raw_bytes, ftw_thumb_long_side_px());
  free(head);
  if(status < 0) return ft_fail(error, "%s", ftw_error(run->render_engine));
  if(qx_cli_engine_library_size(run->engine, "render_band_rows",
                                &run->band_rows, error) != 0) {
    return -1;
  }
  return read_the_layout(run, error);
}

static int32_t open_staged(staged_file* staged, const char* path,
                           ft_err* error) {
  snprintf(staged->path, sizeof staged->path, "%s", path);
  snprintf(staged->being_written, sizeof staged->being_written, "%s%s", path,
           BEING_WRITTEN_SUFFIX);
  staged->file = fopen(staged->being_written, "wb");
  if(staged->file == NULL) {
    return ft_fail(error, "%s: %s", path, strerror(errno));
  }
  return 0;
}

static int32_t put_staged(staged_file* staged, const uint8_t* bytes,
                          size_t length, ft_err* error) {
  if(length == 0) return 0;
  if(fwrite(bytes, 1, length, staged->file) != length) {
    return ft_fail(error, "%s: %s", staged->path, strerror(errno));
  }
  return 0;
}

static int32_t close_staged(staged_file* staged, ft_err* error) {
  int closed = fclose(staged->file);
  staged->file = NULL;
  if(closed != 0 || rename(staged->being_written, staged->path) != 0) {
    int saved = errno;
    remove(staged->being_written);
    return ft_fail(error, "%s: %s", staged->path, strerror(saved));
  }
  return 0;
}

static void abort_staged(staged_file* staged) {
  if(staged->file == NULL) return;
  fclose(staged->file);
  staged->file = NULL;
  remove(staged->being_written);
}

static int32_t read_band(render_run* run, uint32_t row, uint8_t* band,
                         size_t* band_bytes, ft_err* error) {
  uint32_t rows_left = run->layout.rows - row;
  uint32_t rows = rows_left < run->band_rows ? rows_left : run->band_rows;
  size_t want = (size_t)rows * run->layout.row_bytes;
  uint64_t at =
    run->layout.data_offset_bytes + (uint64_t)row * run->layout.row_bytes;
  if(qx_cli_recipe_read_rows(&run->opened, at, band, want, error) != 0) {
    return -1;
  }
  *band_bytes = want;
  return 0;
}

static int32_t clean_unless_measuring(render_run* run, bool is_measuring,
                                      const uint8_t** rows, size_t* row_bytes,
                                      ft_err* error) {
  if(is_measuring || run->is_dusted == false) return 0;
  return qx_cli_dust_push(&run->dust, *rows, *row_bytes, rows, row_bytes,
                          error);
}

static int32_t pass_over_the_rows(render_run* run, bool is_measuring,
                                  int32_t* rows_left, ft_err* error) {
  size_t band_room = (size_t)run->band_rows * run->layout.row_bytes;
  uint8_t* band = malloc(band_room);
  if(band == NULL) return ft_fail(error, "out of memory");
  ftw* engine = run->render_engine;
  int32_t result = 0;
  for(uint32_t row = 0; result == 0 && row < run->layout.rows;
      row += run->band_rows) {
    size_t band_bytes = 0;
    const uint8_t* rows = band;
    result = read_band(run, row, band, &band_bytes, error);
    if(result == 0) {
      result =
        clean_unless_measuring(run, is_measuring, &rows, &band_bytes, error);
    }
    if(result != 0 || band_bytes == 0) continue;
    int left = is_measuring ? ftw_render_measure(engine, rows, band_bytes)
                            : ftw_render_rows(engine, rows, band_bytes);
    if(left < 0) {
      result = ft_fail(error, "%s", ftw_error(engine));
    } else {
      *rows_left = left;
      result =
        put_staged(&run->jpeg, ftw_out(engine), ftw_out_len(engine), error);
    }
  }
  free(band);
  return result;
}

static int32_t open_the_files(render_run* run, ft_err* error) {
  char jpeg[PATH_BYTES];
  char thumbs[PATH_BYTES];
  char thumb[PATH_BYTES];
  if(scan_path(run, qx_cli_text_member_or_empty(run->opened.check, "jpg_path"),
               jpeg, error) != 0 ||
     scan_path(run, "out/thumbs", thumbs, error) != 0 ||
     scan_path(run,
               qx_cli_text_member_or_empty(run->opened.check, "thumb_path"),
               thumb, error) != 0 ||
     make_folder_unless_there(thumbs, error) != 0) {
    return -1;
  }
  if(open_staged(&run->jpeg, jpeg, error) != 0) return -1;
  return open_staged(&run->thumb, thumb, error);
}

static double frame_ppi(const render_run* run) {
  double ppi = qx_cli_recipe_number_or_nan(run->opened.entry, "ppi");
  bool has_own_ppi = isnan(ppi) == false && ppi != 0;
  return has_own_ppi ? ppi
                     : qx_cli_recipe_number_or_nan(run->opened.scan, "ppi");
}

static int32_t begin_dust_removal(render_run* run, ft_err* error) {
  if(run->layout.row_bytes != run->layout.columns * RGB16_BYTES_PER_PIXEL) {
    return ft_fail(error, "%s: rows of %u bytes; dust removal reads 16-bit RGB",
                   qx_cli_text_member_or_empty(run->opened.check, "raw"),
                   (unsigned)run->layout.row_bytes);
  }
  return qx_cli_dust_begin(&run->dust, run->engine,
                           (int32_t)run->layout.columns,
                           (int32_t)run->layout.rows, frame_ppi(run), error);
}

static int32_t render_the_jpeg(render_run* run, ft_err* error) {
  if(open_the_files(run, error) != 0) return -1;
  int32_t rows_left = 0;
  if(pass_over_the_rows(run, true, &rows_left, error) != 0 ||
     (run->is_dusted && begin_dust_removal(run, error) != 0) ||
     pass_over_the_rows(run, false, &rows_left, error) != 0 ||
     qx_cli_dust_end(&run->dust, error) != 0) {
    return -1;
  }
  if(rows_left > 0) {
    return ft_fail(error, "the engine still waits for %d rows of %s",
                   (int)rows_left,
                   qx_cli_text_member_or_empty(run->opened.check, "raw"));
  }
  ftw* engine = run->render_engine;
  int jpeg_tail_bytes = ftw_render_end(engine);
  if(jpeg_tail_bytes < 0) return ft_fail(error, "%s", ftw_error(engine));
  size_t out_bytes = ftw_out_len(engine);
  if(out_bytes <= (size_t)jpeg_tail_bytes) {
    return ft_fail(error, "the engine made no thumb");
  }
  const uint8_t* out = ftw_out(engine);
  if(put_staged(&run->jpeg, out, (size_t)jpeg_tail_bytes, error) != 0 ||
     put_staged(&run->thumb, out + jpeg_tail_bytes,
                out_bytes - (size_t)jpeg_tail_bytes, error) != 0 ||
     close_staged(&run->jpeg, error) != 0 ||
     close_staged(&run->thumb, error) != 0) {
    return -1;
  }
  run->is_written = true;
  return 0;
}

static int32_t write_out_facts(const void* context, ft_text_buffer* out,
                               ft_err* error) {
  (void)error;
  const render_run* run = context;
  ft_append_text(out, "{\"scan\":");
  qx_json_write(run->opened.scan, out);
  ft_append_format(out, ",\"n\":%d,\"file\":", (int)run->frame);
  qx_json_write(qx_json_get(run->opened.check, "jpg_path"), out);
  ft_append_text(out, ",\"thumb\":");
  qx_json_write(qx_json_get(run->opened.check, "thumb_path"), out);
  ft_append_text(out, ",\"libft\":");
  qx_json_write_string(run->version, out);
  ft_append_text(out, "}");
  return 0;
}

static int32_t write_record_facts(const void* context, ft_text_buffer* out,
                                  ft_err* error) {
  static const char* const READ_WORDS_SAID_EMPTY_WHEN_MISSING[] = {"state",
                                                                   "why"};
  const record_facts* facts = context;
  ft_append_text(out, "{\"read\":");
  if(qx_cli_engine_write_missing_texts_as_empty(
       facts->read, READ_WORDS_SAID_EMPTY_WHEN_MISSING,
       sizeof READ_WORDS_SAID_EMPTY_WHEN_MISSING /
         sizeof READ_WORDS_SAID_EMPTY_WHEN_MISSING[0],
       out, error) != 0) {
    return -1;
  }
  ft_append_format(out, ",\"n\":%d,\"out\":", (int)facts->frame);
  qx_json_write(facts->out, out);
  ft_append_format(out,
                   ",\"raw\":{\"columns\":%u,\"rows\":%u},"
                   "\"review_holds\":false}",
                   (unsigned)facts->layout->columns,
                   (unsigned)facts->layout->rows);
  return 0;
}

static int32_t write_out_change(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const out_change* change = context;
  ft_append_format(out,
                   "{\"op\":\"out\",\"n\":%d,\"out\":", (int)change->frame);
  qx_json_write(change->out, out);
  ft_append_text(out, ",\"existing\":true,\"keeps_the_older_jpeg\":true}");
  return 0;
}

static int32_t take_the_raw_size_the_record_filled(qx_cli_scan_file* file,
                                                   const qx_json* recorded,
                                                   int32_t frame,
                                                   ft_err* error) {
  qx_json* entry = (qx_json*)qx_cli_library_frame_or_null(file->scan, frame);
  const qx_json* filled = qx_json_get(
    qx_cli_library_frame_or_null(qx_json_get(recorded, "scan"), frame), "raw");
  if(entry == NULL || filled == NULL) return 0;
  if(qx_json_set(entry, "raw", qx_json_new_copy(filled)) != 0) {
    return ft_fail(error, "out of memory");
  }
  return 0;
}

static int32_t record_the_render(render_run* run, ft_err* error) {
  qx_json* now = qx_cli_library_read_state(run->engine, run->library_folder,
                                           run->place, error);
  if(now == NULL) return -1;
  qx_json* out =
    qx_cli_engine_library(run->engine, "out", write_out_facts, run, error);
  record_facts facts = {now, run->frame, out, &run->layout};
  qx_json* recorded =
    out != NULL ? qx_cli_engine_library(run->engine, "record",
                                        write_record_facts, &facts, error)
                : NULL;
  int32_t result = recorded != NULL ? 0 : -1;
  const char* why = qx_cli_text_member_or_empty(recorded, "why");
  if(result == 0 && why[0] != '\0') {
    result = qx_cli_library_fail_naming_the_record(run->place, why, error);
  }
  char* scan_text =
    result == 0 ? qx_json_to_text(qx_json_get(now, "scan")) : NULL;
  if(result == 0 && scan_text == NULL) result = ft_fail(error, "out of memory");
  qx_cli_scan_file file;
  memset(&file, 0, sizeof file);
  if(result == 0) {
    result = qx_cli_scan_file_take(&file, run->engine, run->library_folder,
                                   run->place, scan_text, error);
  }
  if(result == 0) {
    result =
      take_the_raw_size_the_record_filled(&file, recorded, run->frame, error);
  }
  if(result == 0) {
    out_change change = {run->frame, out};
    result = qx_cli_scan_file_change(&file, write_out_change, &change, error);
  }
  qx_cli_scan_file_free(&file);
  qx_json_free(recorded);
  qx_json_free(out);
  free(scan_text);
  qx_json_free(now);
  return result;
}

static int32_t read_the_version(render_run* run, ft_err* error) {
  if(ftw_version(run->engine) < 0) {
    return ft_fail(error, "version: %s", ftw_error(run->engine));
  }
  snprintf(run->version, sizeof run->version, "%.*s",
           (int)ftw_out_len(run->engine), (const char*)ftw_out(run->engine));
  return 0;
}

static int32_t check_and_open(render_run* run, ft_err* error) {
  if(qx_cli_library_check(run->library_folder, run->engine, error) != 0) {
    return -1;
  }
  char folder[PATH_BYTES];
  char out_folder[PATH_BYTES];
  if(scan_path(run, "", folder, error) != 0 ||
     scan_path(run, "out", out_folder, error) != 0) {
    return -1;
  }
  struct stat seen;
  if(stat(folder, &seen) != 0 || S_ISDIR(seen.st_mode) == false) {
    return ft_fail(error, "scan %s: not in the library", run->place->id);
  }
  if(make_folder_unless_there(out_folder, error) != 0) return -1;
  qx_json* listed = qx_cli_library_listed_names(run->engine, out_folder, error);
  if(listed == NULL) return -1;
  int32_t result = qx_cli_recipe_open(
    &run->opened, run->engine, run->library_folder, run->place, run->frame,
    qx_json_get(listed, "names"), error);
  qx_json_free(listed);
  if(result != 0) return -1;
  run->is_dusted = qx_json_is_js_truthy(qx_json_get(run->opened.entry, "dust"));
  return 0;
}

static void say_rendered(const render_run* run) {
  char words[WORDS_BYTES + PATH_BYTES];
  snprintf(words, sizeof words, "rendered %s",
           qx_cli_text_member_or_empty(run->opened.check, "jpg_path"));
  tell(run, words, false);
  qx_cli_develop_tell_written(
    run->is_json, run->place->folder,
    qx_cli_text_member_or_empty(run->opened.check, "jpg_path"));
  qx_cli_develop_tell_written(
    run->is_json, run->place->folder,
    qx_cli_text_member_or_empty(run->opened.check, "thumb_path"));
}

static void say_failed(const render_run* run, const ft_err* error) {
  char words[WORDS_BYTES + PATH_BYTES];
  if(run->is_written) {
    snprintf(words, sizeof words,
             "%s and its thumb written, %s not "
             "updated: %s",
             qx_cli_text_member_or_empty(run->opened.check, "jpg_path"),
             run->place->record, error->message);
  } else {
    snprintf(
      words, sizeof words,
      "frame %d not rendered: %s; out/ and %s left as they were",
      (int)qx_cli_library_frame_number_or_0(run->opened.scan, run->frame),
      error->message, run->place->record);
  }
  tell(run, words, true);
}

int32_t qx_cli_render_frame(ftw* engine, const char* library_folder,
                            const qx_cli_place* place, int32_t frame,
                            bool is_json) {
  render_run run;
  memset(&run, 0, sizeof run);
  run.engine = engine;
  run.library_folder = library_folder;
  run.place = place;
  run.frame = frame;
  run.is_json = is_json;
  ft_err error = {""};
  int32_t result = check_and_open(&run, &error);
  if(result == 0) result = begin_the_render(&run, &error);
  if(result == 0) result = render_the_jpeg(&run, &error);
  if(result == 0) result = read_the_version(&run, &error);
  if(result == 0) result = record_the_render(&run, &error);
  qx_cli_dust_free(&run.dust);
  abort_staged(&run.jpeg);
  abort_staged(&run.thumb);
  if(result == 0) {
    say_rendered(&run);
  } else {
    say_failed(&run, &error);
  }
  if(run.render_engine != NULL) {
    ftw_render_abort(run.render_engine);
    ftw_free(run.render_engine);
  }
  qx_cli_recipe_close(&run.opened);
  return result;
}

qx_cli_exit qx_cli_render_frames(ftw* engine, const char* library_folder,
                                 const qx_cli_place* place,
                                 const int32_t* frames, uint32_t frame_count,
                                 bool is_json) {
  uint32_t failed = 0;
  for(uint32_t index = 0; index < frame_count; index++) {
    if(qx_cli_render_frame(engine, library_folder, place, frames[index],
                           is_json) != 0) {
      failed++;
    }
  }
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, place->id, 0, NULL},
      {"frames", QX_CLI_FIELD_NUMBER, NULL, frame_count, NULL},
      {"rendered", QX_CLI_FIELD_NUMBER, NULL, frame_count - failed, NULL}};
    qx_cli_print_json_line("rendered", fields,
                           sizeof fields / sizeof fields[0]);
  }
  return failed == 0 ? QX_CLI_EXIT_OK : QX_CLI_EXIT_FAILED;
}

static uint32_t find_unrendered_frames(
  const qx_json* look, int32_t frames[QX_CLI_RENDER_FRAMES_MAX]) {
  uint32_t count = 0;
  const qx_json* list = qx_json_get(look, "frames");
  for(const qx_json* frame =
        list != NULL && list->type == QX_JSON_ARRAY ? list->first : NULL;
      frame != NULL && count < QX_CLI_RENDER_FRAMES_MAX; frame = frame->next) {
    if(qx_json_string_is(qx_json_get(frame, "raw"), "ok") &&
       qx_json_string_is(qx_json_get(frame, "out"), "not rendered")) {
      frames[count++] = (int32_t)qx_cli_recipe_number_or_nan(frame, "n");
    }
  }
  return count;
}

static qx_cli_exit render_the_unrendered_of(ftw* engine,
                                            const char* library_folder,
                                            const qx_cli_place* place,
                                            const qx_json* look, bool is_json) {
  if(qx_cli_library_is_opened_or_say_why(place, look) == false) {
    return QX_CLI_EXIT_FAILED;
  }
  int32_t frames[QX_CLI_RENDER_FRAMES_MAX];
  uint32_t count = find_unrendered_frames(look, frames);
  if(count == 0) {
    fprintf(stderr,
            "qx: scan %s: every frame with a raw has its JPEG and "
            "thumb: nothing rendered\n",
            place->id);
  }
  return qx_cli_render_frames(engine, library_folder, place, frames, count,
                              is_json);
}

static qx_cli_exit render_the_unrendered(ftw* engine,
                                         const qx_cli_render_options* options,
                                         const qx_cli_place* places,
                                         uint32_t count) {
  ft_err error = {""};
  qx_json** looks = qx_cli_viewer_looks_or_null(engine, options->library_folder,
                                                places, count, &error);
  if(looks == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  qx_cli_exit result = QX_CLI_EXIT_OK;
  for(uint32_t index = 0; index < count; index++) {
    if(render_the_unrendered_of(engine, options->library_folder, &places[index],
                                looks[index],
                                options->is_json) != QX_CLI_EXIT_OK) {
      result = QX_CLI_EXIT_FAILED;
    }
  }
  qx_cli_viewer_free_looks(looks, count);
  return result;
}

qx_cli_exit qx_cli_render(const qx_cli_render_options* options) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  int32_t frame = 0;
  qx_cli_place* places = NULL;
  uint32_t count = 0;
  qx_cli_exit result;
  if(qx_cli_viewer_find_places(engine, options->library_folder,
                               options->scan_name,
                               options->frame_or_0_for_the_unrendered, &frame,
                               &places, &count, &error) != 0) {
    fprintf(stderr, "qx: %s\n", error.message);
    result = QX_CLI_EXIT_FAILED;
  } else if(frame > 0) {
    result = qx_cli_render_frames(engine, options->library_folder, places,
                                  &frame, 1, options->is_json);
  } else {
    result = render_the_unrendered(engine, options, places, count);
  }
  free(places);
  ftw_free(engine);
  return result;
}
