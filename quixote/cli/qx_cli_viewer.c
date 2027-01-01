/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_viewer.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "qx_cli_engine.h"
#include "qx_text.h"

#define SCANS_FOLDER "scans"
#define LIBRARY_FILE "library.json"
#define LIBRARY_FILE_BYTES_MAX (64 * 1024)
#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES
#define FIRST_LISTING_ROOM 16

typedef struct listed_file {
  char* path;
  double size_bytes;
} listed_file;

typedef struct file_listing {
  listed_file* files;
  size_t count;
  size_t room;
  bool is_out_of_memory;
} file_listing;

typedef struct name_listing {
  char** names;
  size_t count;
  size_t room;
  bool is_out_of_memory;
} name_listing;

typedef struct folder_files {
  const file_listing* files;
  const qx_cli_place* places;
  qx_json** states;
  uint32_t preview_count;
} folder_files;

typedef struct look_input {
  const folder_files* folder;
  uint32_t preview_index;
} look_input;

typedef struct look_parts {
  const char* id;
  const qx_json* state;
  const qx_json* engine_look_or_null;
} look_parts;

typedef struct library_state {
  bool is_read_only;
  char why[PATH_BYTES];
} library_state;

static const qx_json* first_listed_name(const qx_json* listed) {
  const qx_json* names = qx_json_get(listed, "names");
  return names != NULL && names->type == QX_JSON_ARRAY ? names->first : NULL;
}

static bool is_folder(const char* path) {
  struct stat seen;
  return stat(path, &seen) == 0 && S_ISDIR(seen.st_mode);
}

static bool join_path(char path[PATH_BYTES], const char* first,
                      const char* second) {
  int written = snprintf(path, PATH_BYTES, "%s/%s", first, second);
  return written >= 0 && written < PATH_BYTES;
}

static void keep_file(file_listing* listing, const char* path,
                      double size_bytes) {
  if(listing->count == listing->room) {
    size_t room = listing->room == 0 ? FIRST_LISTING_ROOM : listing->room * 2;
    listed_file* grown = realloc(listing->files, room * sizeof *grown);
    if(grown == NULL) {
      listing->is_out_of_memory = true;
      return;
    }
    listing->files = grown;
    listing->room = room;
  }
  char* copy = strdup(path);
  if(copy == NULL) {
    listing->is_out_of_memory = true;
    return;
  }
  listing->files[listing->count++] = (listed_file){copy, size_bytes};
}

static void free_files(file_listing* listing) {
  for(size_t index = 0; index < listing->count; index++) {
    free(listing->files[index].path);
  }
  free(listing->files);
  memset(listing, 0, sizeof *listing);
}

static void list_tree(ftw* engine, const char* folder, const char* path_prefix,
                      file_listing* listing) {
  ft_err error = {""};
  qx_json* listed = qx_cli_library_listed_names(engine, folder, &error);
  if(listed == NULL) listing->is_out_of_memory = true;
  for(const qx_json* name = first_listed_name(listed); name != NULL;
      name = name->next) {
    if(name->type != QX_JSON_STRING) continue;
    char full[PATH_BYTES];
    char inside[PATH_BYTES];
    int full_length =
      snprintf(full, sizeof full, "%s/%s", folder, name->string);
    int inside_length =
      snprintf(inside, sizeof inside, "%s%s", path_prefix, name->string);
    if(full_length < 0 ||
       full_length >= (int)sizeof full ||
       inside_length < 0 ||
       inside_length + 1 >= (int)sizeof inside) {
      continue;
    }
    struct stat seen;
    if(stat(full, &seen) != 0) continue;
    if(S_ISDIR(seen.st_mode)) {
      strcat(inside, "/");
      list_tree(engine, full, inside, listing);
    } else {
      keep_file(listing, inside, (double)seen.st_size);
    }
  }
  qx_json_free(listed);
}

static const qx_json* first_item(const qx_json* list) {
  return list != NULL && list->type == QX_JSON_ARRAY ? list->first : NULL;
}

static bool is_named_in_frame(const qx_json* frame, const char* path) {
  const qx_json* out = qx_json_get(frame, "out");
  if(qx_json_string_is(qx_json_get(qx_json_get(frame, "raw"), "file"), path) ||
     qx_json_string_is(qx_json_get(out, "file"), path) ||
     qx_json_string_is(qx_json_get(out, "thumb"), path)) {
    return true;
  }
  for(const qx_json* earlier = first_item(qx_json_get(frame, "earlier"));
      earlier != NULL; earlier = earlier->next) {
    if(qx_json_string_is(earlier, path)) return true;
  }
  return false;
}

static bool is_readable(const qx_json* state) {
  return qx_json_string_is(qx_json_get(state, "state"), "ok");
}

static bool is_named_in_record(const qx_json* state, const char* path) {
  if(is_readable(state) == false) return false;
  const qx_json* scan = qx_json_get(state, "scan");
  if(qx_json_string_is(qx_json_get(scan, "proxy"), path)) return true;
  for(const qx_json* frame = first_item(qx_json_get(scan, "frames"));
      frame != NULL; frame = frame->next) {
    if(is_named_in_frame(frame, path)) return true;
  }
  return false;
}

static bool is_first_readable(const folder_files* folder,
                              uint32_t preview_index) {
  for(uint32_t index = 0; index < preview_index; index++) {
    if(is_readable(folder->states[index])) return false;
  }
  return true;
}

static bool is_file_of_no_preview(const folder_files* folder,
                                  const char* path) {
  for(uint32_t index = 0; index < folder->preview_count; index++) {
    if(strcmp(folder->places[index].record, path) == 0 ||
       is_named_in_record(folder->states[index], path)) {
      return false;
    }
  }
  return true;
}

static void write_files_json(const look_input* input, ft_text_buffer* out) {
  const folder_files* folder = input->folder;
  const qx_json* state = folder->states[input->preview_index];
  bool shows_the_unnamed = is_first_readable(folder, input->preview_index);
  ft_append_text(out, "[");
  bool is_first = true;
  for(size_t index = 0; index < folder->files->count; index++) {
    const listed_file* file = &folder->files->files[index];
    bool is_shown =
      is_named_in_record(state, file->path) ||
      (shows_the_unnamed && is_file_of_no_preview(folder, file->path));
    if(is_shown == false) continue;
    ft_append_text(out, is_first ? "[" : ",[");
    is_first = false;
    qx_json_write_string(file->path, out);
    ft_append_text(out, ",");
    qx_json_write_js_number(file->size_bytes, out);
    ft_append_text(out, "]");
  }
  ft_append_text(out, "]");
}

static int32_t scan_folder_path(const char* library_folder,
                                const char* scan_folder, char path[PATH_BYTES],
                                ft_err* error) {
  int written = snprintf(path, PATH_BYTES, "%s/%s/%s", library_folder,
                         SCANS_FOLDER, scan_folder);
  if(written < 0 || written >= PATH_BYTES) {
    return ft_fail(error, "%s: path too long", scan_folder);
  }
  return 0;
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

static int32_t write_look(const void* context, ft_text_buffer* out,
                          ft_err* error) {
  (void)error;
  const look_parts* parts = context;
  bool is_ok = qx_json_string_is(qx_json_get(parts->state, "state"), "ok") &&
               parts->engine_look_or_null != NULL;
  ft_append_text(out, "{\"id\":");
  qx_json_write_string(parts->id, out);
  ft_append_text(out, ",\"state\":");
  write_member_or(parts->state, "state", "\"broken\"", out);
  ft_append_text(out, ",\"why\":");
  write_member_or(parts->state, "why", "\"\"", out);
  ft_append_text(out, ",\"scan\":");
  if(is_ok) {
    write_member_or(parts->state, "scan", "null", out);
    ft_append_text(out, ",\"frames\":");
    write_member_or(parts->engine_look_or_null, "frames", "[]", out);
    ft_append_text(out, ",\"proxy\":");
    write_member_or(parts->engine_look_or_null, "proxy", "\"none\"", out);
    ft_append_text(out, ",\"unknown\":");
    write_member_or(parts->engine_look_or_null, "unknown", "[]", out);
  } else {
    ft_append_text(out,
                   "null,\"frames\":[],\"proxy\":\"none\","
                   "\"unknown\":[]");
  }
  ft_append_text(out, "}");
  return 0;
}

static int32_t write_look_input(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const look_input* input = context;
  const qx_json* state = input->folder->states[input->preview_index];
  ft_append_text(out, "{\"scan\":");
  qx_json_write(qx_json_get(state, "scan"), out);
  ft_append_text(out, ",\"files\":");
  write_files_json(input, out);
  ft_append_text(out, "}");
  return 0;
}

static qx_json* look_of_a_readable_scan(ftw* engine, const look_input* input,
                                        ft_err* error) {
  char* text = qx_write_into_new_text(write_look_input, input, error);
  if(text == NULL) return NULL;
  int status = ftw_library_view_look(engine, text, strlen(text));
  free(text);
  return qx_cli_engine_json_answer(engine, status, "library look", error);
}

static qx_json* look_at_a_preview(ftw* engine, const folder_files* folder,
                                  uint32_t preview_index, ft_err* error) {
  const qx_json* state = folder->states[preview_index];
  qx_json* engine_look = NULL;
  if(is_readable(state)) {
    look_input input = {folder, preview_index};
    engine_look = look_of_a_readable_scan(engine, &input, error);
    if(engine_look == NULL) return NULL;
  }
  look_parts parts = {folder->places[preview_index].id, state, engine_look};
  char* text = qx_write_into_new_text(write_look, &parts, error);
  qx_json* look =
    text != NULL ? qx_json_parse(text, strlen(text), error) : NULL;
  free(text);
  qx_json_free(engine_look);
  return look;
}

void qx_cli_viewer_free_looks(qx_json** looks, uint32_t count) {
  for(uint32_t index = 0; looks != NULL && index < count; index++) {
    qx_json_free(looks[index]);
  }
  free(looks);
}

static int32_t read_the_states(ftw* engine, const char* library_folder,
                               const folder_files* folder, ft_err* error) {
  for(uint32_t index = 0; index < folder->preview_count; index++) {
    folder->states[index] = qx_cli_library_read_state(
      engine, library_folder, &folder->places[index], error);
    if(folder->states[index] == NULL) return -1;
  }
  return 0;
}

qx_json** qx_cli_viewer_looks_or_null(ftw* engine, const char* library_folder,
                                      const qx_cli_place* places_of_a_folder,
                                      uint32_t count, ft_err* error) {
  char path[PATH_BYTES];
  if(count == 0 ||
     scan_folder_path(library_folder, places_of_a_folder[0].folder, path,
                      error) != 0) {
    return NULL;
  }
  file_listing files = {NULL, 0, 0, false};
  qx_json** states = calloc(count, sizeof *states);
  qx_json** looks = calloc(count, sizeof *looks);
  list_tree(engine, path, "", &files);
  folder_files folder = {&files, places_of_a_folder, states, count};
  int32_t result = 0;
  if(states == NULL || looks == NULL || files.is_out_of_memory) {
    result = ft_fail(error, "out of memory");
  }
  if(result == 0) {
    result = read_the_states(engine, library_folder, &folder, error);
  }
  for(uint32_t index = 0; result == 0 && index < count; index++) {
    looks[index] = look_at_a_preview(engine, &folder, index, error);
    if(looks[index] == NULL) result = -1;
  }
  free_files(&files);
  qx_cli_viewer_free_looks(states, count);
  if(result == 0) return looks;
  qx_cli_viewer_free_looks(looks, count);
  return NULL;
}

int32_t qx_cli_viewer_check_scan_name(const char* scan_name, ft_err* error) {
  if(scan_name[0] == '\0' ||
     strchr(scan_name, '/') != NULL ||
     strcmp(scan_name, ".") == 0 ||
     strcmp(scan_name, "..") == 0 ||
     strlen(scan_name) >= QX_CLI_PLACE_ID_BYTES) {
    return ft_fail(error, "%s: not a scan's name (its folder in scans/)",
                   scan_name);
  }
  return 0;
}

int32_t qx_cli_viewer_find_places(ftw* engine, const char* library_folder,
                                  const char* scan_name,
                                  int32_t number_or_0_for_every_preview,
                                  int32_t* n_or_0, qx_cli_place** places,
                                  uint32_t* count, ft_err* error) {
  *places = NULL;
  *count = 0;
  *n_or_0 = 0;
  if(qx_cli_viewer_check_scan_name(scan_name, error) != 0 ||
     qx_cli_library_check(library_folder, engine, error) != 0) {
    return -1;
  }
  if(number_or_0_for_every_preview == 0) {
    return qx_cli_library_places_named(engine, library_folder, scan_name,
                                       places, count, error);
  }
  *places = malloc(sizeof **places);
  if(*places == NULL) return ft_fail(error, "out of memory");
  if(qx_cli_library_place_of_frame(engine, library_folder, scan_name,
                                   number_or_0_for_every_preview, *places,
                                   n_or_0, error) != 0) {
    free(*places);
    *places = NULL;
    return -1;
  }
  *count = 1;
  return 0;
}

static char* read_library_file_or_null(const char* path) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return NULL;
  char* text = malloc(LIBRARY_FILE_BYTES_MAX + 1);
  size_t got = text != NULL ? fread(text, 1, LIBRARY_FILE_BYTES_MAX, file) : 0;
  fclose(file);
  if(text != NULL) text[got] = '\0';
  return text;
}

static int32_t read_library_state(const char* library_folder, ftw* engine,
                                  library_state* state, ft_err* error) {
  memset(state, 0, sizeof *state);
  char path[PATH_BYTES];
  join_path(path, library_folder, LIBRARY_FILE);
  char* text = read_library_file_or_null(path);
  if(text == NULL) {
    return ft_fail(error,
                   "%s: not a library (no readable %s): qx library init "
                   "makes one",
                   library_folder, LIBRARY_FILE);
  }
  qx_json* answer = qx_cli_engine_json_answer(
    engine, ftw_library_state(engine, text, strlen(text)), "library", error);
  free(text);
  if(answer == NULL) return -1;
  const qx_json* name = qx_json_get(answer, "state");
  const char* why = qx_cli_text_member_or_empty(answer, "why");
  int32_t result = 0;
  if(qx_json_string_is(name, "newer")) {
    state->is_read_only = true;
    snprintf(state->why, sizeof state->why, "%s", why);
  } else if(qx_json_string_is(name, "library") == false) {
    result = ft_fail(error, "%s: %s: %s", library_folder,
                     qx_cli_text_member_or_empty(answer, "state"), why);
  }
  qx_json_free(answer);
  join_path(path, library_folder, SCANS_FOLDER);
  if(result == 0 && access(path, F_OK) == 0 && is_folder(path) == false) {
    result =
      ft_fail(error, "%s: scans is a file, not a folder", library_folder);
  }
  return result;
}

static void keep_name(name_listing* listing, const char* name) {
  if(listing->count == listing->room) {
    size_t room = listing->room == 0 ? FIRST_LISTING_ROOM : listing->room * 2;
    char** grown = realloc(listing->names, room * sizeof *grown);
    if(grown == NULL) {
      listing->is_out_of_memory = true;
      return;
    }
    listing->names = grown;
    listing->room = room;
  }
  char* copy = strdup(name);
  if(copy == NULL) {
    listing->is_out_of_memory = true;
    return;
  }
  listing->names[listing->count++] = copy;
}

static void free_names(name_listing* listing) {
  for(size_t index = 0; index < listing->count; index++) {
    free(listing->names[index]);
  }
  free(listing->names);
  memset(listing, 0, sizeof *listing);
}

static int compare_names_for_qsort(const void* a, const void* b) {
  return strcmp(*(char* const*)a, *(char* const*)b);
}

static void sort_names(name_listing* listing) {
  if(listing->count == 0) return;
  qsort(listing->names, listing->count, sizeof *listing->names,
        compare_names_for_qsort);
}

static void list_scans(ftw* engine, const char* library_folder,
                       name_listing* scans, name_listing* not_scans) {
  char folder[PATH_BYTES];
  if(join_path(folder, library_folder, SCANS_FOLDER) == false) return;
  ft_err error = {""};
  qx_json* listed = qx_cli_library_listed_names(engine, folder, &error);
  if(listed == NULL) scans->is_out_of_memory = true;
  for(const qx_json* name = first_listed_name(listed); name != NULL;
      name = name->next) {
    char path[PATH_BYTES];
    char inside[PATH_BYTES];
    if(name->type != QX_JSON_STRING ||
       join_path(path, folder, name->string) == false ||
       join_path(inside, SCANS_FOLDER, name->string) == false) {
      continue;
    }
    if(is_folder(path)) {
      keep_name(scans, name->string);
    } else {
      keep_name(not_scans, inside);
    }
  }
  qx_json_free(listed);
  sort_names(scans);
  sort_names(not_scans);
}

static int32_t write_tiles_input(const void* context, ft_text_buffer* out,
                                 ft_err* error) {
  (void)error;
  const void* const* parts = context;
  const library_state* state = parts[1];
  ft_append_text(out, "{\"look\":");
  qx_json_write(parts[0], out);
  ft_append_text(out, state->is_read_only
                        ? ",\"read_only\":true,\"writable\":false}"
                        : ",\"read_only\":false,\"writable\":true}");
  return 0;
}

static void print_tile_words(const qx_json* tile) {
  const char* size = qx_cli_text_member_or_empty(tile, "size");
  printf("  %s  %s%s%s\n", qx_cli_text_member_or_empty(tile, "label"),
         qx_cli_text_member_or_empty(tile, "state"),
         size[0] != '\0' ? "  " : "", size);
}

static void print_scan(const qx_cli_place* place, const qx_json* look,
                       const qx_json* tiles, bool is_json) {
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, place->id, 0, NULL},
      {"folder", QX_CLI_FIELD_TEXT, place->folder, 0, NULL},
      {"state", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(look, "state")},
      {"note", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "note")},
      {"bad", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "bad")},
      {"tiles", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "tiles")},
      {"unknown", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "unknown")}};
    qx_cli_print_json_line("scan", fields, sizeof fields / sizeof fields[0]);
    return;
  }
  printf("%s  %s\n", place->id, qx_cli_text_member_or_empty(tiles, "note"));
  const qx_json* list = qx_json_get(tiles, "tiles");
  for(const qx_json* tile =
        list != NULL && list->type == QX_JSON_ARRAY ? list->first : NULL;
      tile != NULL; tile = tile->next) {
    print_tile_words(tile);
  }
  const char* unknown = qx_cli_text_member_or_empty(tiles, "unknown");
  if(unknown[0] != '\0') printf("  %s\n", unknown);
  fflush(stdout);
}

static int32_t show_preview(ftw* engine, const qx_cli_place* place,
                            const qx_json* look, const library_state* state,
                            bool is_json, ft_err* error) {
  const void* parts[] = {look, state};
  char* input = qx_write_into_new_text(write_tiles_input, parts, error);
  if(input == NULL) return -1;
  int status = ftw_library_view_tiles(engine, input, strlen(input));
  free(input);
  qx_json* tiles =
    qx_cli_engine_json_answer(engine, status, "library tiles", error);
  if(tiles == NULL) return -1;
  print_scan(place, look, tiles, is_json);
  qx_json_free(tiles);
  return 0;
}

static int32_t show_folder(ftw* engine, const char* library_folder,
                           const char* folder, const library_state* state,
                           bool is_json, ft_err* error) {
  qx_cli_place* places = NULL;
  uint32_t count = 0;
  if(qx_cli_library_previews(engine, library_folder, folder, &places, &count,
                             error) != 0) {
    return -1;
  }
  qx_json** looks =
    qx_cli_viewer_looks_or_null(engine, library_folder, places, count, error);
  int32_t result = looks != NULL ? 0 : -1;
  for(uint32_t index = 0; result == 0 && index < count; index++) {
    result =
      show_preview(engine, &places[index], looks[index], state, is_json, error);
  }
  qx_cli_viewer_free_looks(looks, count);
  free(places);
  return result;
}

static int32_t write_names_json(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const name_listing* listing = context;
  ft_append_text(out, "[");
  for(size_t index = 0; index < listing->count; index++) {
    if(index > 0) ft_append_text(out, ",");
    qx_json_write_string(listing->names[index], out);
  }
  ft_append_text(out, "]");
  return 0;
}

static void print_library(const char* library_folder,
                          const library_state* state, const name_listing* scans,
                          const name_listing* not_scans, bool is_json) {
  if(is_json) {
    char* unknown_text =
      qx_write_into_new_text(write_names_json, not_scans, NULL);
    qx_json* unknown =
      unknown_text != NULL
        ? qx_json_parse(unknown_text, strlen(unknown_text), NULL)
        : NULL;
    qx_cli_json_field fields[] = {
      {"folder", QX_CLI_FIELD_TEXT, library_folder, 0, NULL},
      {"scans", QX_CLI_FIELD_NUMBER, NULL, (double)scans->count, NULL},
      {"read_only", QX_CLI_FIELD_NUMBER, NULL, state->is_read_only ? 1 : 0,
       NULL},
      {"unknown", QX_CLI_FIELD_JSON, NULL, 0, unknown}};
    qx_cli_print_json_line(
      "library", fields,
      sizeof fields / sizeof fields[0] - (unknown == NULL ? 1 : 0));
    qx_json_free(unknown);
    free(unknown_text);
    return;
  }
  printf("library %s: %u scan%s", library_folder, (unsigned)scans->count,
         scans->count == 1 ? "" : "s");
  if(state->is_read_only) {
    printf(" (%s: read only, nothing is developed or written)", state->why);
  }
  printf("\n");
  if(not_scans->count > 0) {
    printf("not scans (left as they are):");
    for(size_t index = 0; index < not_scans->count; index++) {
      printf("%s %s", index == 0 ? "" : ",", not_scans->names[index]);
    }
    printf("\n");
  }
  fflush(stdout);
}

qx_cli_exit qx_cli_viewer_list(const char* library_folder, bool is_json) {
  ftw* engine = ftw_new();
  if(engine == NULL) {
    fprintf(stderr, "qx: out of memory for the engine\n");
    return QX_CLI_EXIT_FAILED;
  }
  ft_err error = {""};
  library_state state;
  qx_cli_exit result = QX_CLI_EXIT_OK;
  name_listing scans = {NULL, 0, 0, false};
  name_listing not_scans = {NULL, 0, 0, false};
  if(read_library_state(library_folder, engine, &state, &error) != 0) {
    result = QX_CLI_EXIT_FAILED;
  } else {
    list_scans(engine, library_folder, &scans, &not_scans);
    if(scans.is_out_of_memory || not_scans.is_out_of_memory) {
      ft_fail(&error, "out of memory");
      result = QX_CLI_EXIT_FAILED;
    }
  }
  if(result == QX_CLI_EXIT_OK) {
    print_library(library_folder, &state, &scans, &not_scans, is_json);
  }
  for(size_t at = scans.count; result == QX_CLI_EXIT_OK && at > 0; at--) {
    if(show_folder(engine, library_folder, scans.names[at - 1], &state, is_json,
                   &error) != 0) {
      result = QX_CLI_EXIT_FAILED;
    }
  }
  if(result != QX_CLI_EXIT_OK) fprintf(stderr, "qx: %s\n", error.message);
  free_names(&scans);
  free_names(&not_scans);
  ftw_free(engine);
  return result;
}

static int32_t remove_tree(const char* path, uint32_t* files_removed,
                           ft_err* error) {
  struct stat seen;
  if(lstat(path, &seen) != 0) {
    return ft_fail(error, "%s: %s", path, strerror(errno));
  }
  if(S_ISDIR(seen.st_mode) == false) {
    if(remove(path) != 0) {
      return ft_fail(error, "%s: %s", path, strerror(errno));
    }
    *files_removed += 1;
    return 0;
  }
  DIR* opened = opendir(path);
  if(opened == NULL) return ft_fail(error, "%s: %s", path, strerror(errno));
  int32_t result = 0;
  for(struct dirent* entry = readdir(opened); result == 0 && entry != NULL;
      entry = readdir(opened)) {
    if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
      continue;
    }
    char inside[PATH_BYTES];
    int written = snprintf(inside, sizeof inside, "%s/%s", path, entry->d_name);
    result = written < 0 || written >= (int)sizeof inside
               ? ft_fail(error, "%s/%s: path too long", path, entry->d_name)
               : remove_tree(inside, files_removed, error);
  }
  closedir(opened);
  if(result == 0 && rmdir(path) != 0) {
    result = ft_fail(error, "%s: %s", path, strerror(errno));
  }
  return result;
}

static int32_t check_names_a_folder(ftw* engine, const char* library_folder,
                                    const char* name, ft_err* error) {
  qx_cli_place place;
  if(qx_cli_library_place(engine, library_folder, name, &place, error) != 0) {
    return -1;
  }
  if(strcmp(place.folder, name) == 0 ||
     qx_cli_library_has_folder(library_folder, place.folder) == false) {
    return 0;
  }
  return ft_fail(error,
                 "%s: a preview, not a folder: qx rm %s deletes the whole "
                 "folder",
                 name, place.folder);
}

static int32_t delete_folder(const char* library_folder, const char* name,
                             uint32_t* files_removed, ft_err* error) {
  if(qx_cli_viewer_check_scan_name(name, error) != 0) return -1;
  ftw* engine = ftw_new();
  if(engine == NULL) return ft_fail(error, "out of memory for the engine");
  int32_t result = qx_cli_library_check(library_folder, engine, error);
  if(result == 0) {
    result = check_names_a_folder(engine, library_folder, name, error);
  }
  ftw_free(engine);
  if(result != 0) return -1;
  char path[PATH_BYTES];
  if(scan_folder_path(library_folder, name, path, error) != 0) return -1;
  struct stat seen;
  if(lstat(path, &seen) != 0 || S_ISDIR(seen.st_mode) == false) {
    return ft_fail(error, "scan %s: not in the library", name);
  }
  return remove_tree(path, files_removed, error);
}

qx_cli_exit qx_cli_viewer_delete(const char* library_folder, const char* folder,
                                 bool is_json) {
  ft_err error = {""};
  uint32_t files_removed = 0;
  if(delete_folder(library_folder, folder, &files_removed, &error) != 0) {
    fprintf(stderr, "qx: delete %s: %s\n", folder, error.message);
    if(files_removed > 0) {
      fprintf(stderr, "qx: %u file%s deleted before it stopped\n",
              (unsigned)files_removed, files_removed == 1 ? "" : "s");
    }
    return QX_CLI_EXIT_FAILED;
  }
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, folder, 0, NULL},
      {"files", QX_CLI_FIELD_NUMBER, NULL, files_removed, NULL}};
    qx_cli_print_json_line("deleted", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: deleted %s and its %u file%s\n", folder,
          (unsigned)files_removed, files_removed == 1 ? "" : "s");
  return QX_CLI_EXIT_OK;
}
