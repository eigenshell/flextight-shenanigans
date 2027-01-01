/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_look.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "qx_cli_develop.h"
#include "qx_cli_dust.h"
#include "qx_cli_engine.h"
#include "qx_cli_library.h"
#include "qx_cli_recipe.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_viewer.h"
#include "qx_text.h"

#define RGBA_BYTES_PER_PIXEL 4
#define RGB_BYTES_PER_PIXEL 3
#define RGB16_BYTES_PER_PIXEL 6
#define FOLDER_MODE 0755
#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES

#define TURN_PARTS 6

typedef enum turn_part {
  TURN_ACROSS_X,
  TURN_ACROSS_Y,
  TURN_DOWN_X,
  TURN_DOWN_Y,
  TURN_SHIFT_X,
  TURN_SHIFT_Y
} turn_part;

typedef struct look_want {
  const qx_cli_place* place;
  int32_t frame;
  const qx_json* scan;
  const qx_json* entry;
  const qx_cli_print_settings* settings;
  const qx_json* reset_or_null;
  const qx_json* detail_or_null;
  const char* dust_or_null;
} look_want;

typedef struct look_print {
  int32_t width_px;
  int32_t height_px;
  int64_t turn[TURN_PARTS];
  const uint8_t* rgba;
} look_print;

typedef struct turn_facts {
  const qx_json* orientation_or_null;
  int32_t width_px;
  int32_t height_px;
} turn_facts;

static void write_member_unless_missing(const char* key, const qx_json* value,
                                        ft_text_buffer* out) {
  if(value == NULL) return;
  ft_append_format(out, ",\"%s\":", key);
  qx_json_write(value, out);
}

static void write_wanted_four_numbers(const look_want* want, const char* key,
                                      const int32_t* asked_or_null,
                                      ft_text_buffer* out) {
  if(asked_or_null != NULL) {
    ft_append_format(out, ",\"%s\":[%d,%d,%d,%d]", key, (int)asked_or_null[0],
                     (int)asked_or_null[1], (int)asked_or_null[2],
                     (int)asked_or_null[3]);
    return;
  }
  const qx_json* from =
    want->reset_or_null != NULL ? want->reset_or_null : want->entry;
  write_member_unless_missing(key, qx_json_get(from, key), out);
}

static bool does_the_wanted_film_print_on(const look_want* want,
                                          const qx_json* paper_or_null) {
  if(want->settings->emulsion_or_null == NULL ||
     qx_json_is_js_truthy(paper_or_null) == false)
    return true;
  const ft_emulsion* emulsion =
    ft_find_emulsion(want->settings->emulsion_or_null);
  const ft_paper* paper = ft_find_paper(paper_or_null->string);
  return emulsion == NULL ||
         paper == NULL ||
         ft_check_paper(paper, emulsion, NULL) == 0;
}

static void write_wanted_print(const look_want* want, ft_text_buffer* out) {
  const qx_cli_print_settings* settings = want->settings;
  if(settings->emulsion_or_null != NULL) {
    ft_append_text(out, ",\"emulsion\":");
    qx_json_write_string(settings->emulsion_or_null, out);
  } else {
    write_member_unless_missing("emulsion", qx_json_get(want->scan, "emulsion"),
                                out);
  }
  if(settings->paper_or_null != NULL) {
    ft_append_text(out, ",\"paper\":");
    qx_json_write_string(qx_cli_print_paper_id(settings->paper_or_null), out);
  } else {
    const qx_json* paper = qx_json_get(want->entry, "paper");
    if(does_the_wanted_film_print_on(want, paper)) {
      write_member_unless_missing("paper", paper, out);
    } else {
      ft_append_text(out, ",\"paper\":\"\"");
    }
  }
  write_wanted_four_numbers(
    want, "cmyd", settings->has_clicks ? settings->cmyd_clicks : NULL, out);
  write_wanted_four_numbers(want, "tone",
                            settings->has_tone ? settings->tone : NULL, out);
  if(settings->has_rotate) {
    ft_append_format(out, ",\"rotate\":%d", (int)settings->clockwise_degrees);
  } else {
    write_member_unless_missing("rotate", qx_json_get(want->entry, "rotate"),
                                out);
  }
}

static int32_t write_want(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  (void)error;
  const look_want* want = context;
  ft_append_text(out, "{\"id\":");
  qx_json_write_string(want->place->id, out);
  ft_append_format(out, ",\"n\":%d", (int)want->frame);
  write_wanted_print(want, out);
  const qx_json* dust_from =
    want->reset_or_null != NULL ? want->reset_or_null : want->entry;
  if(want->dust_or_null != NULL) {
    bool is_on = strcmp(want->dust_or_null, "on") == 0;
    ft_append_text(out, is_on ? ",\"dust\":true" : ",\"dust\":false");
  } else {
    write_member_unless_missing("dust", qx_json_get(dust_from, "dust"), out);
  }
  const qx_json* detail = want->detail_or_null != NULL
                            ? want->detail_or_null
                            : qx_json_get(want->entry, "detail");
  ft_append_text(out, ",\"detail\":");
  if(qx_json_is_object(detail)) {
    qx_json_write(detail, out);
  } else {
    ft_append_text(out, "{}");
  }
  ft_append_text(out, "}");
  return 0;
}

static int32_t check_the_wanted_print(const qx_json* wanted, int32_t frame,
                                      ft_err* error) {
  qx_cli_recipe recipe;
  qx_cli_recipe_of_the_frame(wanted, wanted, &recipe);
  recipe.detail_or_null = NULL;
  recipe.job_or_null = NULL;
  ftw* checker = ftw_new();
  if(checker == NULL) return ft_fail(error, "out of memory for the engine");
  int32_t result = qx_cli_recipe_set(checker, frame, &recipe, error);
  ftw_free(checker);
  if(result != 0) {
    char said[sizeof error->message];
    snprintf(said, sizeof said, "%s", error->message);
    return ft_fail(error, "not kept: %s", said);
  }
  return 0;
}

static int32_t write_merge_input(const void* context, ft_text_buffer* out,
                                 ft_err* error) {
  (void)error;
  const qx_json* const* parts = context;
  ft_append_text(out, "{\"read\":");
  qx_json_write(parts[0], out);
  ft_append_text(out, ",\"want\":");
  qx_json_write(parts[1], out);
  ft_append_text(out, "}");
  return 0;
}

static qx_json* merge_the_want(ftw* engine, const qx_cli_look_options* options,
                               const qx_cli_place* place, const qx_json* wanted,
                               ft_err* error) {
  qx_json* now =
    qx_cli_library_read_state(engine, options->library_folder, place, error);
  if(now == NULL) return NULL;
  const qx_json* parts[] = {now, wanted};
  char* input = qx_write_into_new_text(write_merge_input, parts, error);
  qx_json_free(now);
  if(input == NULL) return NULL;
  int status = ftw_library_view_merge(engine, input, strlen(input));
  free(input);
  qx_json* merged =
    qx_cli_engine_json_answer(engine, status, "editor merge", error);
  const char* why = qx_cli_text_member_or_empty(merged, "why");
  if(merged != NULL && why[0] != '\0') {
    qx_cli_library_fail_naming_the_record(place, why, error);
    ft_fail(error, "not kept: %s", error->message);
    qx_json_free(merged);
    return NULL;
  }
  return merged;
}

static int32_t save_the_merged(ftw* engine, const qx_cli_look_options* options,
                               const qx_cli_place* place, const qx_json* merged,
                               ft_err* error) {
  char* text = qx_json_to_text(qx_json_get(merged, "scan"));
  if(text == NULL) return ft_fail(error, "out of memory");
  qx_cli_scan_file file;
  memset(&file, 0, sizeof file);
  int32_t result = qx_cli_scan_file_take(&file, engine, options->library_folder,
                                         place, text, error);
  if(result == 0) result = qx_cli_scan_file_save(&file, error);
  qx_cli_scan_file_free(&file);
  free(text);
  return result;
}

static int32_t write_noise_reduction_facts(const void* context,
                                           ft_text_buffer* out, ft_err* error) {
  (void)error;
  const qx_cli_look_options* options = context;
  bool is_on = strcmp(options->noise_reduction_or_null, "on") == 0;
  ft_append_text(out, is_on ? "{\"on\":true}" : "{\"on\":false}");
  return 0;
}

static int32_t ask_the_print_rules(ftw* engine,
                                   const qx_cli_look_options* options,
                                   qx_json** reset, qx_json** detail,
                                   ft_err* error) {
  if(options->is_reset) {
    *reset = qx_cli_engine_print_rule(engine, "reset", qx_cli_engine_write_text,
                                      "{}", error);
    if(*reset == NULL) return -1;
  }
  if(options->noise_reduction_or_null != NULL) {
    *detail = qx_cli_engine_print_rule(
      engine, "detail", write_noise_reduction_facts, options, error);
    if(*detail == NULL) return -1;
  }
  return 0;
}

static qx_json* keep_the_look(ftw* engine, const qx_cli_look_options* options,
                              const qx_cli_recipe_frame* opened,
                              ft_err* error) {
  qx_json* reset = NULL;
  qx_json* detail = NULL;
  char* text = NULL;
  if(ask_the_print_rules(engine, options, &reset, &detail, error) == 0) {
    look_want want = {opened->place,
                      options->frame,
                      opened->scan,
                      opened->entry,
                      &options->settings,
                      reset,
                      detail != NULL ? detail : qx_json_get(reset, "detail"),
                      options->dust_or_null};
    text = qx_write_into_new_text(write_want, &want, error);
  }
  qx_json_free(reset);
  qx_json_free(detail);
  qx_json* wanted =
    text != NULL ? qx_json_parse(text, strlen(text), error) : NULL;
  free(text);
  if(wanted == NULL) return NULL;
  qx_json* merged = NULL;
  if(check_the_wanted_print(wanted, options->frame, error) == 0) {
    merged = merge_the_want(engine, options, opened->place, wanted, error);
  }
  qx_json_free(wanted);
  if(merged != NULL &&
     save_the_merged(engine, options, opened->place, merged, error) != 0) {
    qx_json_free(merged);
    return NULL;
  }
  return merged;
}

static int32_t write_view_input(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const qx_json* const* parts = context;
  ft_append_text(out, "{\"frame\":");
  qx_json_write(parts[1], out);
  write_member_unless_missing("emulsion", qx_json_get(parts[0], "emulsion"),
                              out);
  write_member_unless_missing("paper", qx_json_get(parts[1], "paper"), out);
  ft_append_text(out, "}");
  return 0;
}

static void print_choices(const char* what, const qx_json* options,
                          const char* own_or_null) {
  printf("%s choices:", what);
  bool is_first = true;
  if(own_or_null != NULL) {
    printf(" %s (%s)", QX_CLI_PRINT_OWN_PAPER_WORD, own_or_null);
    is_first = false;
  }
  for(const qx_json* option = options != NULL ? options->first : NULL;
      option != NULL; option = option->next) {
    printf("%s %s%s", is_first ? "" : ",",
           qx_cli_text_member_or_empty(option, "id"),
           qx_json_is_js_truthy(qx_json_get(option, "selected")) ? " *" : "");
    is_first = false;
  }
  printf("\n");
}

static void print_four_numbers(const char* what, const qx_json* list_or_null) {
  printf("%s:", what);
  for(const qx_json* number = list_or_null != NULL ? list_or_null->first : NULL;
      number != NULL; number = number->next) {
    printf("%s%g", number == list_or_null->first ? " " : ",", number->number);
  }
  printf("\n");
}

static void print_view_words(const qx_cli_place* place, const qx_json* view,
                             const qx_json* scan, const qx_json* entry) {
  const qx_json* papers = qx_json_get(view, "papers");
  const char* paper = qx_cli_text_member_or_empty(entry, "paper");
  printf("scan %s frame %d: %s\n", place->id,
         (int)qx_cli_recipe_number_or_nan(entry, "number"),
         qx_cli_text_member_or_empty(view, "state"));
  printf("film: %s\n", qx_cli_text_member_or_empty(scan, "emulsion"));
  print_choices("film", qx_json_get(view, "films"), NULL);
  printf("paper: %s\n", paper[0] != '\0' ? paper : QX_CLI_PRINT_OWN_PAPER_WORD);
  if(papers != NULL && papers->count > 0) {
    print_choices("paper", papers, qx_cli_text_member_or_empty(view, "own"));
  } else {
    printf("paper choices: %s\n", qx_cli_text_member_or_empty(view, "own"));
  }
  print_four_numbers("clicks c,m,y,d", qx_json_get(entry, "cmyd"));
  print_four_numbers("tone blacks,shadows,highlights,whites",
                     qx_json_get(entry, "tone"));
  printf("rotate: %g\n", qx_cli_recipe_number_or_nan(entry, "rotate"));
  const qx_json* nr_sensor =
    qx_json_get(qx_json_get(entry, "detail"), "nr_sensor");
  printf("dust removal: %s, noise reduction: %s\n",
         qx_json_is_js_truthy(qx_json_get(entry, "dust")) ? "on" : "off",
         nr_sensor != NULL &&
             nr_sensor->type == QX_JSON_NUMBER &&
             nr_sensor->number > 0
           ? "on"
           : "off");
  fflush(stdout);
}

static int32_t show_the_view(ftw* engine, const qx_cli_look_options* options,
                             const qx_cli_place* place, const qx_json* scan,
                             const qx_json* entry, ft_err* error) {
  const qx_json* parts[] = {scan, entry};
  char* input = qx_write_into_new_text(write_view_input, parts, error);
  if(input == NULL) return -1;
  int status = ftw_library_view_editor(engine, input, strlen(input));
  free(input);
  qx_json* view =
    qx_cli_engine_json_answer(engine, status, "editor view", error);
  if(view == NULL) return -1;
  if(options->is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, place->id, 0, NULL},
      {"frame", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(entry, "number")},
      {"emulsion", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(scan, "emulsion")},
      {"paper", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(entry, "paper")},
      {"cmyd", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(entry, "cmyd")},
      {"tone", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(entry, "tone")},
      {"rotate", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(entry, "rotate")},
      {"view", QX_CLI_FIELD_JSON, NULL, 0, view}};
    size_t count = sizeof fields / sizeof fields[0];
    size_t kept = 0;
    for(size_t index = 0; index < count; index++) {
      bool is_missing =
        fields[index].kind == QX_CLI_FIELD_JSON && fields[index].value == NULL;
      if(is_missing == false) fields[kept++] = fields[index];
    }
    qx_cli_print_json_line("look", fields, kept);
  } else {
    print_view_words(place, view, scan, entry);
  }
  qx_json_free(view);
  return 0;
}

static int64_t shown_place(const int64_t turn[TURN_PARTS], turn_part across,
                           turn_part down, turn_part shift, uint32_t column,
                           uint32_t row) {
  int64_t twice_the_centre = turn[across] * (2 * (int64_t)column + 1) +
                             turn[down] * (2 * (int64_t)row + 1) +
                             2 * turn[shift];
  return (twice_the_centre - 1) / 2;
}

static int32_t write_pixmap(const char* path, const look_print* print,
                            ft_err* error) {
  uint32_t width_px = (uint32_t)print->width_px;
  uint32_t height_px = (uint32_t)print->height_px;
  bool is_side_swapped = print->turn[TURN_ACROSS_X] == 0;
  uint32_t shown_width_px = is_side_swapped ? height_px : width_px;
  uint32_t shown_height_px = is_side_swapped ? width_px : height_px;
  size_t shown_bytes =
    (size_t)shown_width_px * shown_height_px * RGB_BYTES_PER_PIXEL;
  uint8_t* shown = malloc(shown_bytes > 0 ? shown_bytes : 1);
  if(shown == NULL) return ft_fail(error, "out of memory");
  for(uint32_t row = 0; row < height_px; row++) {
    for(uint32_t column = 0; column < width_px; column++) {
      int64_t shown_column = shown_place(
        print->turn, TURN_ACROSS_X, TURN_DOWN_X, TURN_SHIFT_X, column, row);
      int64_t shown_row = shown_place(print->turn, TURN_ACROSS_Y, TURN_DOWN_Y,
                                      TURN_SHIFT_Y, column, row);
      if(shown_column < 0 ||
         shown_column >= shown_width_px ||
         shown_row < 0 ||
         shown_row >= shown_height_px) {
        free(shown);
        return ft_fail(error, "look: the turn puts a pixel off the picture");
      }
      const uint8_t* from =
        print->rgba + ((size_t)row * width_px + column) * RGBA_BYTES_PER_PIXEL;
      uint8_t* to =
        shown + ((size_t)shown_row * shown_width_px + (size_t)shown_column) *
                  RGB_BYTES_PER_PIXEL;
      memcpy(to, from, RGB_BYTES_PER_PIXEL);
    }
  }
  FILE* file = fopen(path, "wb");
  bool is_written = file != NULL &&
                    fprintf(file, "P6\n%u %u\n255\n", (unsigned)shown_width_px,
                            (unsigned)shown_height_px) > 0 &&
                    fwrite(shown, 1, shown_bytes, file) == shown_bytes;
  if(file != NULL && fclose(file) != 0) is_written = false;
  free(shown);
  if(is_written == false) {
    return ft_fail(error, "%s: %s", path, strerror(errno));
  }
  return 0;
}

static int32_t read_the_scanned_rows(ftw* engine,
                                     const qx_cli_recipe_frame* opened,
                                     ftw* looker, const qx_json* layout,
                                     ft_err* error) {
  uint32_t band_rows = 0;
  if(qx_cli_engine_library_size(engine, "look_band_rows", &band_rows, error) !=
     0) {
    return -1;
  }
  uint32_t rows = (uint32_t)qx_cli_recipe_number_or_nan(layout, "rows");
  uint32_t row_step = (uint32_t)qx_cli_recipe_number_or_nan(layout, "row_step");
  size_t row_bytes = (size_t)qx_cli_recipe_number_or_nan(layout, "row_bytes");
  uint64_t data = (uint64_t)qx_cli_recipe_number_or_nan(layout, "data");
  if(row_step == 0 || row_bytes == 0) {
    return ft_fail(error, "look: the engine gave no row layout");
  }
  uint32_t kept_rows = (rows + row_step - 1) / row_step;
  uint8_t* band = malloc(band_rows * row_bytes);
  if(band == NULL) return ft_fail(error, "out of memory");
  int32_t result = 0;
  for(uint32_t kept = 0; result == 0 && kept < kept_rows; kept += band_rows) {
    uint32_t count =
      kept_rows - kept < band_rows ? kept_rows - kept : band_rows;
    for(uint32_t index = 0; result == 0 && index < count; index++) {
      uint64_t at = data + (uint64_t)(kept + index) * row_step * row_bytes;
      result = qx_cli_recipe_read_rows(opened, at, band + index * row_bytes,
                                       row_bytes, error);
    }
    if(result == 0 && ftw_look_rows(looker, 0, band, count * row_bytes) < 0) {
      result = ft_fail(error, "%s", ftw_error(looker));
    }
  }
  free(band);
  return result;
}

static int32_t begin_the_look(ftw* engine, const qx_cli_recipe_frame* opened,
                              const qx_json* scan, const qx_json* entry,
                              ftw* looker, qx_json** layout, ft_err* error) {
  uint32_t long_side_px = 0;
  if(qx_cli_engine_library_size(engine, "look_long_side_px", &long_side_px,
                                error) != 0) {
    return -1;
  }
  qx_cli_recipe recipe;
  qx_cli_recipe_of_the_frame(scan, entry, &recipe);
  recipe.detail_or_null = NULL;
  if(qx_cli_recipe_set(looker, opened->frame, &recipe, error) != 0) return -1;
  size_t head_bytes = 0;
  uint8_t* head = qx_cli_recipe_read_head(opened, &head_bytes, error);
  if(head == NULL) return -1;
  int status = ftw_look_begin(looker, opened->frame, head, head_bytes,
                              (size_t)opened->raw_bytes, (int)long_side_px);
  free(head);
  if(status < 0) return ft_fail(error, "%s", ftw_error(looker));
  *layout = qx_cli_recipe_fields(looker, error);
  if(*layout == NULL) return -1;
  return read_the_scanned_rows(engine, opened, looker, *layout, error);
}

static int32_t write_turn_facts(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const turn_facts* facts = context;
  ft_append_text(out, "{\"orientation\":");
  if(facts->orientation_or_null != NULL) {
    qx_json_write(facts->orientation_or_null, out);
  } else {
    ft_append_text(out, "null");
  }
  ft_append_format(out, ",\"width\":%d,\"height\":%d}", (int)facts->width_px,
                   (int)facts->height_px);
  return 0;
}

static int32_t read_the_turn(ftw* engine, const turn_facts* facts,
                             int64_t turn[TURN_PARTS], ft_err* error) {
  qx_json* answer =
    qx_cli_engine_library(engine, "turn", write_turn_facts, facts, error);
  if(answer == NULL) return -1;
  const qx_json* transform = qx_json_get(answer, "transform");
  const qx_json* part = transform != NULL && transform->type == QX_JSON_ARRAY
                          ? transform->first
                          : NULL;
  uint32_t count = 0;
  for(; part != NULL && part->type == QX_JSON_NUMBER && count < TURN_PARTS;
      part = part->next) {
    turn[count++] = (int64_t)part->number;
  }
  qx_json_free(answer);
  if(count != TURN_PARTS)
    return ft_fail(error, "look: the engine gave no turn");
  return 0;
}

static int32_t write_one_look_print(ftw* engine, ftw* looker, bool is_base,
                                    bool is_dust_removed, int32_t long_side_px,
                                    const char* path, ft_err* error) {
  look_print print;
  memset(&print, 0, sizeof print);
  int status = is_base
                 ? ftw_look_print_base(looker, long_side_px, &print.width_px,
                                       &print.height_px)
                 : ftw_look_print(looker, is_dust_removed ? 1 : 0, long_side_px,
                                  &print.width_px, &print.height_px);
  if(status < 0) return ft_fail(error, "%s", ftw_error(looker));
  qx_json* fields = qx_cli_recipe_fields(looker, error);
  if(fields == NULL) return -1;
  turn_facts facts = {qx_json_get(fields, "orientation"), print.width_px,
                      print.height_px};
  int32_t turned = read_the_turn(engine, &facts, print.turn, error);
  qx_json_free(fields);
  if(turned != 0) return -1;
  print.rgba = ftw_out(looker);
  size_t wanted_bytes =
    (size_t)print.width_px * print.height_px * RGBA_BYTES_PER_PIXEL;
  if(print.width_px <= 0 ||
     print.height_px <= 0 ||
     ftw_out_len(looker) < wanted_bytes) {
    return ft_fail(error, "look: the engine gave no picture");
  }
  return write_pixmap(path, &print, error);
}

static int32_t push_the_look_through_dust_removal(
  ftw* engine, ftw* looker, const uint8_t* rows, uint32_t columns,
  uint32_t row_count, double look_ppi, ft_err* error) {
  uint32_t band_rows = 0;
  if(qx_cli_engine_library_size(engine, "look_band_rows", &band_rows, error) !=
     0) {
    return -1;
  }
  qx_cli_dust dust;
  if(qx_cli_dust_begin(&dust, engine, (int32_t)columns, (int32_t)row_count,
                       look_ppi, error) != 0) {
    qx_cli_dust_free(&dust);
    return -1;
  }
  int32_t result = 0;
  if(ftw_look_rows(looker, 1, NULL, 0) < 0) {
    result = ft_fail(error, "%s", ftw_error(looker));
  }
  size_t row_bytes = (size_t)columns * RGB16_BYTES_PER_PIXEL;
  for(uint32_t row = 0; result == 0 && row < row_count; row += band_rows) {
    uint32_t count = row_count - row < band_rows ? row_count - row : band_rows;
    const uint8_t* cleaned = NULL;
    size_t cleaned_bytes = 0;
    result = qx_cli_dust_push(&dust, rows + row * row_bytes, count * row_bytes,
                              &cleaned, &cleaned_bytes, error);
    if(result == 0 &&
       cleaned_bytes > 0 &&
       ftw_look_rows(looker, 1, cleaned, cleaned_bytes) < 0) {
      result = ft_fail(error, "%s", ftw_error(looker));
    }
  }
  if(result == 0) result = qx_cli_dust_end(&dust, error);
  qx_cli_dust_free(&dust);
  return result;
}

static int32_t clean_the_look(ftw* engine, ftw* looker, double look_ppi,
                              ft_err* error) {
  if(ftw_look_scanned_dng_rows(looker) < 0) {
    return ft_fail(error, "%s", ftw_error(looker));
  }
  qx_json* fields = qx_cli_recipe_fields(looker, error);
  if(fields == NULL) return -1;
  uint32_t columns = (uint32_t)qx_cli_recipe_number_or_nan(fields, "columns");
  uint32_t rows = (uint32_t)qx_cli_recipe_number_or_nan(fields, "rows");
  qx_json_free(fields);
  size_t length = ftw_out_len(looker);
  if(length != (size_t)columns * rows * RGB16_BYTES_PER_PIXEL) {
    return ft_fail(error, "look: the engine gave no rows as scanned");
  }
  uint8_t* scanned = malloc(length > 0 ? length : 1);
  if(scanned == NULL) return ft_fail(error, "out of memory");
  memcpy(scanned, ftw_out(looker), length);
  int32_t result = push_the_look_through_dust_removal(
    engine, looker, scanned, columns, rows, look_ppi, error);
  free(scanned);
  return result;
}

static int32_t write_the_compare(ftw* engine,
                                 const qx_cli_look_options* options,
                                 const qx_cli_recipe_frame* opened,
                                 const qx_json* scan, const qx_json* entry,
                                 ft_err* error) {
  const char* folder = options->compare_folder_or_null;
  if(mkdir(folder, FOLDER_MODE) != 0 && errno != EEXIST) {
    return ft_fail(error, "%s: %s", folder, strerror(errno));
  }
  ftw* looker = ftw_new();
  if(looker == NULL) return ft_fail(error, "out of memory for the engine");
  qx_json* layout = NULL;
  int32_t result =
    begin_the_look(engine, opened, scan, entry, looker, &layout, error);
  bool is_dust_removed = qx_json_is_js_truthy(qx_json_get(entry, "dust"));
  if(result == 0 && is_dust_removed) {
    qx_cli_develop_tell(options->is_json,
                        (int32_t)qx_cli_recipe_number_or_nan(entry, "number"),
                        "dust removal: starting the GPU", false);
    result = clean_the_look(
      engine, looker, qx_cli_recipe_number_or_nan(layout, "look_ppi"), error);
  }
  int32_t width_px = (int32_t)qx_cli_recipe_number_or_nan(layout, "width");
  int32_t height_px = (int32_t)qx_cli_recipe_number_or_nan(layout, "height");
  int32_t long_side_px = width_px > height_px ? width_px : height_px;
  static const char* const NAMES[] = {"current.ppm", "base.ppm"};
  for(uint32_t index = 0; result == 0 && index < 2; index++) {
    char path[PATH_BYTES];
    snprintf(path, sizeof path, "%s/%s", folder, NAMES[index]);
    result = write_one_look_print(engine, looker, index == 1, is_dust_removed,
                                  long_side_px, path, error);
    if(result == 0 && options->is_json) {
      qx_cli_json_field written = {"file", QX_CLI_FIELD_TEXT, path, 0, NULL};
      qx_cli_print_json_line("written", &written, 1);
    }
  }
  qx_json_free(layout);
  ftw_look_end(looker);
  ftw_free(looker);
  return result;
}

static bool has_changes(const qx_cli_look_options* options) {
  const qx_cli_print_settings* settings = &options->settings;
  return options->noise_reduction_or_null != NULL ||
         options->dust_or_null != NULL ||
         options->is_reset ||
         settings->emulsion_or_null != NULL ||
         settings->paper_or_null != NULL ||
         settings->has_clicks ||
         settings->has_tone ||
         settings->has_rotate;
}

static int32_t look_at_the_frame(ftw* engine, const qx_cli_look_options* asked,
                                 ft_err* error) {
  qx_cli_look_options found = *asked;
  const qx_cli_look_options* options = &found;
  if(qx_cli_viewer_check_scan_name(options->scan_name, error) != 0 ||
     qx_cli_library_check(options->library_folder, engine, error) != 0) {
    return -1;
  }
  qx_cli_place place;
  if(qx_cli_library_place_of_frame(engine, options->library_folder,
                                   options->scan_name, asked->frame, &place,
                                   &found.frame, error) != 0) {
    return -1;
  }
  qx_cli_recipe_frame opened;
  int32_t result = qx_cli_recipe_open(&opened, engine, options->library_folder,
                                      &place, options->frame, NULL, error);
  qx_json* merged = NULL;
  if(result == 0 && has_changes(options)) {
    merged = keep_the_look(engine, options, &opened, error);
    if(merged == NULL) result = -1;
  }
  const qx_json* scan =
    merged != NULL ? qx_json_get(merged, "scan") : opened.scan;
  const qx_json* entry = qx_cli_library_frame_or_null(scan, options->frame);
  if(result == 0)
    result = show_the_view(engine, options, &place, scan, entry, error);
  if(result == 0 && options->compare_folder_or_null != NULL) {
    result = write_the_compare(engine, options, &opened, scan, entry, error);
  }
  qx_json_free(merged);
  qx_cli_recipe_close(&opened);
  return result;
}

qx_cli_exit qx_cli_look(const qx_cli_look_options* options) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  int32_t result = look_at_the_frame(engine, options, &error);
  ftw_free(engine);
  if(result != 0) {
    fprintf(stderr, "qx: frame %d: %s\n", (int)options->frame, error.message);
    return QX_CLI_EXIT_FAILED;
  }
  return QX_CLI_EXIT_OK;
}

int32_t qx_cli_look_keep_dust_on(ftw* engine, const char* library_folder,
                                 const qx_cli_place* place, int32_t frame,
                                 ft_err* error) {
  qx_cli_look_options options;
  memset(&options, 0, sizeof options);
  options.library_folder = library_folder;
  options.scan_name = place->id;
  options.frame = frame;
  options.dust_or_null = "on";
  qx_cli_recipe_frame opened;
  if(qx_cli_recipe_open(&opened, engine, library_folder, place, frame, NULL,
                        error) != 0) {
    return -1;
  }
  qx_json* merged = keep_the_look(engine, &options, &opened, error);
  int32_t result = merged != NULL ? 0 : -1;
  qx_json_free(merged);
  qx_cli_recipe_close(&opened);
  return result;
}
