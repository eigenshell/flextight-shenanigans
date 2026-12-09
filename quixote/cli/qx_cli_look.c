/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_look.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "qx_cli_develop.h"
#include "qx_cli_engine.h"
#include "qx_cli_library.h"
#include "qx_cli_recipe.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_viewer.h"
#include "qx_text.h"

#define LOOK_LONG_SIDE_PX_AS_THE_EDITOR_OPENS 2048
#define DNG_ROWS_PER_BAND_AS_THE_EDITOR_READS 256
#define RGBA_BYTES_PER_PIXEL 4
#define RGB_BYTES_PER_PIXEL 3
#define FOLDER_MODE 0755
#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES

typedef enum exif_orientation {
  EXIF_AS_STORED = 1,
  EXIF_MIRRORED_ACROSS = 2,
  EXIF_TURNED_HALF = 3,
  EXIF_MIRRORED_UP_DOWN = 4,
  EXIF_TRANSPOSED = 5,
  EXIF_TURNED_RIGHT = 6,
  EXIF_TRANSVERSED = 7,
  EXIF_TURNED_LEFT = 8
} exif_orientation;

typedef struct look_want {
  const char* scan_id;
  int32_t frame;
  const qx_json* scan;
  const qx_json* entry;
  const qx_cli_print_settings* settings;
} look_want;

typedef struct look_print {
  int32_t width_px;
  int32_t height_px;
  exif_orientation orientation;
  const uint8_t* rgba;
} look_print;

typedef struct pixel_place {
  uint32_t column;
  uint32_t row;
} pixel_place;

static void write_member_unless_missing(const char* key, const qx_json* value,
                                        ft_text_buffer* out) {
  if(value == NULL) return;
  ft_append_format(out, ",\"%s\":", key);
  qx_json_write(value, out);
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
    write_member_unless_missing("paper", qx_json_get(want->scan, "paper"), out);
  }
  if(settings->has_clicks) {
    const int32_t* clicks = settings->cmyd_clicks;
    ft_append_format(out, ",\"cmyd\":[%d,%d,%d,%d]", (int)clicks[0],
                     (int)clicks[1], (int)clicks[2], (int)clicks[3]);
  } else {
    write_member_unless_missing("cmyd", qx_json_get(want->entry, "cmyd"), out);
  }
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
  qx_json_write_string(want->scan_id, out);
  ft_append_format(out, ",\"n\":%d", (int)want->frame);
  write_wanted_print(want, out);
  write_member_unless_missing("dust", qx_json_get(want->entry, "dust"), out);
  const qx_json* detail = qx_json_get(want->entry, "detail");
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
                               const qx_json* wanted, ft_err* error) {
  qx_json* now = qx_cli_viewer_read_scan(engine, options->library_folder,
                                         options->scan_id, error);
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
    ft_fail(error, "not kept: %s", why);
    qx_json_free(merged);
    return NULL;
  }
  return merged;
}

static int32_t save_the_merged(ftw* engine, const qx_cli_look_options* options,
                               const qx_json* merged, ft_err* error) {
  char* text = qx_json_to_text(qx_json_get(merged, "scan"));
  if(text == NULL) return ft_fail(error, "out of memory");
  qx_cli_scan_file file;
  memset(&file, 0, sizeof file);
  int32_t result = qx_cli_scan_file_take(&file, engine, options->library_folder,
                                         options->scan_id, text, error);
  if(result == 0) result = qx_cli_scan_file_save(&file, error);
  qx_cli_scan_file_free(&file);
  free(text);
  return result;
}

static qx_json* keep_the_look(ftw* engine, const qx_cli_look_options* options,
                              const qx_cli_recipe_frame* opened,
                              ft_err* error) {
  look_want want = {options->scan_id, options->frame, opened->scan,
                    opened->entry, &options->settings};
  char* text = qx_write_into_new_text(write_want, &want, error);
  qx_json* wanted =
    text != NULL ? qx_json_parse(text, strlen(text), error) : NULL;
  free(text);
  if(wanted == NULL) return NULL;
  qx_json* merged = NULL;
  if(check_the_wanted_print(wanted, options->frame, error) == 0) {
    merged = merge_the_want(engine, options, wanted, error);
  }
  qx_json_free(wanted);
  if(merged != NULL && save_the_merged(engine, options, merged, error) != 0) {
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
  write_member_unless_missing("paper", qx_json_get(parts[0], "paper"), out);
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

static void print_view_words(const qx_cli_look_options* options,
                             const qx_json* view, const qx_json* scan,
                             const qx_json* entry) {
  const qx_json* papers = qx_json_get(view, "papers");
  const char* paper = qx_cli_text_member_or_empty(scan, "paper");
  printf("scan %s frame %d: %s\n", options->scan_id, (int)options->frame,
         qx_cli_text_member_or_empty(view, "state"));
  printf("film: %s\n", qx_cli_text_member_or_empty(scan, "emulsion"));
  print_choices("film", qx_json_get(view, "films"), NULL);
  printf("paper: %s\n", paper[0] != '\0' ? paper : QX_CLI_PRINT_OWN_PAPER_WORD);
  if(papers != NULL && papers->count > 0) {
    print_choices("paper", papers, qx_cli_text_member_or_empty(view, "own"));
  } else {
    printf("paper choices: %s\n", qx_cli_text_member_or_empty(view, "own"));
  }
  const qx_json* cmyd = qx_json_get(entry, "cmyd");
  printf("clicks c,m,y,d:");
  for(const qx_json* click = cmyd != NULL ? cmyd->first : NULL; click != NULL;
      click = click->next) {
    printf("%s%g", click == cmyd->first ? " " : ",", click->number);
  }
  printf("\nrotate: %g\n", qx_cli_recipe_number_or_nan(entry, "rotate"));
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
                             const qx_json* scan, const qx_json* entry,
                             ft_err* error) {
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
      {"id", QX_CLI_FIELD_TEXT, options->scan_id, 0, NULL},
      {"frame", QX_CLI_FIELD_NUMBER, NULL, options->frame, NULL},
      {"emulsion", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(scan, "emulsion")},
      {"paper", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(scan, "paper")},
      {"cmyd", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(entry, "cmyd")},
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
    print_view_words(options, view, scan, entry);
  }
  qx_json_free(view);
  return 0;
}

static pixel_place place_as_shown(uint32_t column, uint32_t row,
                                  uint32_t width_px, uint32_t height_px,
                                  exif_orientation orientation) {
  uint32_t last_column = width_px - 1;
  uint32_t last_row = height_px - 1;
  switch(orientation) {
    case EXIF_AS_STORED:
      return (pixel_place){column, row};
    case EXIF_MIRRORED_ACROSS:
      return (pixel_place){last_column - column, row};
    case EXIF_TURNED_HALF:
      return (pixel_place){last_column - column, last_row - row};
    case EXIF_MIRRORED_UP_DOWN:
      return (pixel_place){column, last_row - row};
    case EXIF_TRANSPOSED:
      return (pixel_place){row, column};
    case EXIF_TURNED_RIGHT:
      return (pixel_place){last_row - row, column};
    case EXIF_TRANSVERSED:
      return (pixel_place){last_row - row, last_column - column};
    case EXIF_TURNED_LEFT:
      return (pixel_place){row, last_column - column};
  }
  return (pixel_place){column, row};
}

static int32_t write_pixmap(const char* path, const look_print* print,
                            ft_err* error) {
  uint32_t width_px = (uint32_t)print->width_px;
  uint32_t height_px = (uint32_t)print->height_px;
  bool is_side_swapped = print->orientation >= EXIF_TRANSPOSED;
  uint32_t shown_width_px = is_side_swapped ? height_px : width_px;
  uint32_t shown_height_px = is_side_swapped ? width_px : height_px;
  size_t shown_bytes =
    (size_t)shown_width_px * shown_height_px * RGB_BYTES_PER_PIXEL;
  uint8_t* shown = malloc(shown_bytes > 0 ? shown_bytes : 1);
  if(shown == NULL) return ft_fail(error, "out of memory");
  for(uint32_t row = 0; row < height_px; row++) {
    for(uint32_t column = 0; column < width_px; column++) {
      pixel_place place =
        place_as_shown(column, row, width_px, height_px, print->orientation);
      const uint8_t* from =
        print->rgba + ((size_t)row * width_px + column) * RGBA_BYTES_PER_PIXEL;
      uint8_t* to =
        shown + ((size_t)place.row * shown_width_px + place.column) *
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

static int32_t read_the_scanned_rows(const qx_cli_recipe_frame* opened,
                                     ftw* looker, const qx_json* layout,
                                     ft_err* error) {
  uint32_t rows = (uint32_t)qx_cli_recipe_number_or_nan(layout, "rows");
  uint32_t row_step = (uint32_t)qx_cli_recipe_number_or_nan(layout, "row_step");
  size_t row_bytes = (size_t)qx_cli_recipe_number_or_nan(layout, "row_bytes");
  uint64_t data = (uint64_t)qx_cli_recipe_number_or_nan(layout, "data");
  if(row_step == 0 || row_bytes == 0) {
    return ft_fail(error, "look: the engine gave no row layout");
  }
  uint32_t kept_rows = (rows + row_step - 1) / row_step;
  uint8_t* band = malloc(DNG_ROWS_PER_BAND_AS_THE_EDITOR_READS * row_bytes);
  if(band == NULL) return ft_fail(error, "out of memory");
  int32_t result = 0;
  for(uint32_t kept = 0; result == 0 && kept < kept_rows;
      kept += DNG_ROWS_PER_BAND_AS_THE_EDITOR_READS) {
    uint32_t count = kept_rows - kept < DNG_ROWS_PER_BAND_AS_THE_EDITOR_READS
                       ? kept_rows - kept
                       : DNG_ROWS_PER_BAND_AS_THE_EDITOR_READS;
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

static int32_t begin_the_look(const qx_cli_recipe_frame* opened,
                              const qx_json* scan, const qx_json* entry,
                              ftw* looker, qx_json** layout, ft_err* error) {
  qx_cli_recipe recipe;
  qx_cli_recipe_of_the_frame(scan, entry, &recipe);
  recipe.detail_or_null = NULL;
  if(qx_cli_recipe_set(looker, opened->frame, &recipe, error) != 0 ||
     qx_cli_recipe_load_proxy(opened, looker, error) != 0) {
    return -1;
  }
  size_t head_bytes = 0;
  uint8_t* head = qx_cli_recipe_read_head(opened, &head_bytes, error);
  if(head == NULL) return -1;
  int status = ftw_look_begin(looker, opened->frame, head, head_bytes,
                              (size_t)opened->raw_bytes,
                              LOOK_LONG_SIDE_PX_AS_THE_EDITOR_OPENS);
  free(head);
  if(status < 0) return ft_fail(error, "%s", ftw_error(looker));
  *layout = qx_cli_recipe_fields(looker, error);
  if(*layout == NULL) return -1;
  return read_the_scanned_rows(opened, looker, *layout, error);
}

static int32_t write_one_look_print(ftw* looker, bool is_base,
                                    int32_t long_side_px, const char* path,
                                    ft_err* error) {
  look_print print;
  memset(&print, 0, sizeof print);
  int status = is_base ? ftw_look_print_base(looker, long_side_px,
                                             &print.width_px, &print.height_px)
                       : ftw_look_print(looker, 0, long_side_px,
                                        &print.width_px, &print.height_px);
  if(status < 0) return ft_fail(error, "%s", ftw_error(looker));
  qx_json* fields = qx_cli_recipe_fields(looker, error);
  if(fields == NULL) return -1;
  double orientation = qx_cli_recipe_number_or_nan(fields, "orientation");
  qx_json_free(fields);
  print.orientation =
    orientation >= EXIF_AS_STORED && orientation <= EXIF_TURNED_LEFT
      ? (exif_orientation)orientation
      : EXIF_AS_STORED;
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

static int32_t write_the_compare(const qx_cli_look_options* options,
                                 const qx_cli_recipe_frame* opened,
                                 const qx_json* scan, const qx_json* entry,
                                 ft_err* error) {
  const char* folder = options->compare_folder_or_null;
  if(mkdir(folder, FOLDER_MODE) != 0 && errno != EEXIST) {
    return ft_fail(error, "%s: %s", folder, strerror(errno));
  }
  if(qx_json_is_js_truthy(qx_json_get(entry, "dust"))) {
    qx_cli_develop_tell(options->is_json, options->frame,
                        "dust removal needs the GPU, which qx has not yet: "
                        "the look is without it",
                        true);
  }
  ftw* looker = ftw_new();
  if(looker == NULL) return ft_fail(error, "out of memory for the engine");
  qx_json* layout = NULL;
  int32_t result = begin_the_look(opened, scan, entry, looker, &layout, error);
  int32_t width_px = (int32_t)qx_cli_recipe_number_or_nan(layout, "width");
  int32_t height_px = (int32_t)qx_cli_recipe_number_or_nan(layout, "height");
  int32_t long_side_px = width_px > height_px ? width_px : height_px;
  static const char* const NAMES[] = {"current.ppm", "base.ppm"};
  for(uint32_t index = 0; result == 0 && index < 2; index++) {
    char path[PATH_BYTES];
    snprintf(path, sizeof path, "%s/%s", folder, NAMES[index]);
    result =
      write_one_look_print(looker, index == 1, long_side_px, path, error);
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

static bool has_changes(const qx_cli_print_settings* settings) {
  return settings->emulsion_or_null != NULL ||
         settings->paper_or_null != NULL ||
         settings->has_clicks ||
         settings->has_rotate;
}

static int32_t look_at_the_frame(ftw* engine,
                                 const qx_cli_look_options* options,
                                 ft_err* error) {
  if(qx_cli_viewer_check_scan_id(options->scan_id, error) != 0 ||
     qx_cli_library_check(options->library_folder, engine, error) != 0) {
    return -1;
  }
  qx_cli_recipe_frame opened;
  int32_t result =
    qx_cli_recipe_open(&opened, engine, options->library_folder,
                       options->scan_id, options->frame, NULL, error);
  qx_json* merged = NULL;
  if(result == 0 && has_changes(&options->settings)) {
    merged = keep_the_look(engine, options, &opened, error);
    if(merged == NULL) result = -1;
  }
  const qx_json* scan =
    merged != NULL ? qx_json_get(merged, "scan") : opened.scan;
  const qx_json* entry = qx_cli_viewer_frame_or_null(scan, options->frame);
  if(result == 0) result = show_the_view(engine, options, scan, entry, error);
  if(result == 0 && options->compare_folder_or_null != NULL) {
    result = write_the_compare(options, &opened, scan, entry, error);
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
