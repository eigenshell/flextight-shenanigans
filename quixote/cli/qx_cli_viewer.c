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
#include "qx_cli_library.h"
#include "qx_cli_scan_file.h"
#include "qx_text.h"

#define SCANS_FOLDER "scans"
#define SCAN_FILE "scan.json"
#define LIBRARY_FILE "library.json"
#define LIBRARY_FILE_BYTES_MAX (64 * 1024)
#define CHROME_STAGED_WRITE_SUFFIX_THE_PAGES_LISTING_SKIPS ".crswap"
#define SCAN_WITHOUT_ITS_FILE_WHY_AS_THE_PAGE_SAYS "no scan.json"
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

typedef struct look_parts {
  const char* scan_id;
  const qx_json* state;
  const qx_json* engine_look_or_null;
} look_parts;

typedef struct library_state {
  bool is_read_only;
  char why[PATH_BYTES];
} library_state;

static bool is_listed_by_the_page(const char* name) {
  size_t length = strlen(name);
  size_t suffix = sizeof CHROME_STAGED_WRITE_SUFFIX_THE_PAGES_LISTING_SKIPS - 1;
  bool is_staged_write =
    length >= suffix &&
    strcmp(name + length - suffix,
           CHROME_STAGED_WRITE_SUFFIX_THE_PAGES_LISTING_SKIPS) == 0;
  return strcmp(name, ".") != 0 &&
         strcmp(name, "..") != 0 &&
         is_staged_write == false;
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

static void list_tree(const char* folder, const char* path_prefix,
                      file_listing* listing) {
  DIR* opened = opendir(folder);
  if(opened == NULL) return;
  for(struct dirent* entry = readdir(opened); entry != NULL;
      entry = readdir(opened)) {
    if(is_listed_by_the_page(entry->d_name) == false) continue;
    char full[PATH_BYTES];
    char inside[PATH_BYTES];
    int full_length =
      snprintf(full, sizeof full, "%s/%s", folder, entry->d_name);
    int inside_length =
      snprintf(inside, sizeof inside, "%s%s", path_prefix, entry->d_name);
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
      list_tree(full, inside, listing);
    } else {
      keep_file(listing, inside, (double)seen.st_size);
    }
  }
  closedir(opened);
}

static int32_t write_files_json(const void* context, ft_text_buffer* out,
                                ft_err* error) {
  (void)error;
  const file_listing* listing = context;
  ft_append_text(out, "[");
  for(size_t index = 0; index < listing->count; index++) {
    ft_append_text(out, index == 0 ? "[" : ",[");
    qx_json_write_string(listing->files[index].path, out);
    ft_append_text(out, ",");
    qx_json_write_js_number(listing->files[index].size_bytes, out);
    ft_append_text(out, "]");
  }
  ft_append_text(out, "]");
  return 0;
}

static bool has_file(const file_listing* listing, const char* path) {
  for(size_t index = 0; index < listing->count; index++) {
    if(strcmp(listing->files[index].path, path) == 0) return true;
  }
  return false;
}

static int32_t scan_folder_path(const char* library_folder, const char* scan_id,
                                char path[PATH_BYTES], ft_err* error) {
  int written = snprintf(path, PATH_BYTES, "%s/%s/%s", library_folder,
                         SCANS_FOLDER, scan_id);
  if(written < 0 || written >= PATH_BYTES) {
    return ft_fail(error, "%s: path too long", scan_id);
  }
  return 0;
}

static qx_json* broken_without_scan_file(ft_err* error) {
  static const char BROKEN[] =
    "{\"state\":\"broken\",\"why\":"
    "\"" SCAN_WITHOUT_ITS_FILE_WHY_AS_THE_PAGE_SAYS "\",\"scan\":null}";
  return qx_json_parse(BROKEN, sizeof BROKEN - 1, error);
}

qx_json* qx_cli_viewer_read_scan(ftw* engine, const char* library_folder,
                                 const char* scan_id, ft_err* error) {
  char folder[PATH_BYTES];
  char path[PATH_BYTES];
  if(scan_folder_path(library_folder, scan_id, folder, error) != 0) {
    return NULL;
  }
  if(is_folder(folder) == false) {
    ft_fail(error, "scan %s: not in the library", scan_id);
    return NULL;
  }
  if(qx_cli_library_scan_file_path(library_folder, scan_id, SCAN_FILE, path,
                                   error) != 0) {
    return NULL;
  }
  if(access(path, F_OK) != 0) return broken_without_scan_file(error);
  char* text = qx_cli_library_read_scan(library_folder, scan_id, error);
  if(text == NULL) return NULL;
  int status = ftw_scan_state(engine, text, strlen(text));
  free(text);
  return qx_cli_engine_json_answer(engine, status, "scan state", error);
}

const qx_json* qx_cli_viewer_frame_or_null(const qx_json* scan, int32_t frame) {
  const qx_json* frames = qx_json_get(scan, "frames");
  if(frames == NULL || frames->type != QX_JSON_ARRAY) return NULL;
  for(const qx_json* entry = frames->first; entry != NULL;
      entry = entry->next) {
    const qx_json* n = qx_json_get(entry, "n");
    if(n != NULL && n->type == QX_JSON_NUMBER && n->number == frame) {
      return entry;
    }
  }
  return NULL;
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
  qx_json_write_string(parts->scan_id, out);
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

static int32_t write_scan_and_files(const void* context, ft_text_buffer* out,
                                    ft_err* error) {
  const void* const* parts = context;
  ft_append_text(out, "{\"scan\":");
  qx_json_write(qx_json_get(parts[0], "scan"), out);
  ft_append_text(out, ",\"files\":");
  if(write_files_json(parts[1], out, error) != 0) return -1;
  ft_append_text(out, "}");
  return 0;
}

static qx_json* look_of_an_ok_scan(ftw* engine, const qx_json* state,
                                   const file_listing* files, ft_err* error) {
  const void* parts[] = {state, files};
  char* input = qx_write_into_new_text(write_scan_and_files, parts, error);
  if(input == NULL) return NULL;
  int status = ftw_library_view_look(engine, input, strlen(input));
  free(input);
  return qx_cli_engine_json_answer(engine, status, "library look", error);
}

qx_json* qx_cli_viewer_look(ftw* engine, const char* library_folder,
                            const char* scan_id, ft_err* error) {
  char folder[PATH_BYTES];
  if(scan_folder_path(library_folder, scan_id, folder, error) != 0) {
    return NULL;
  }
  file_listing files = {NULL, 0, 0, false};
  list_tree(folder, "", &files);
  if(files.is_out_of_memory) {
    free_files(&files);
    ft_fail(error, "out of memory");
    return NULL;
  }
  qx_json* state =
    has_file(&files, SCAN_FILE)
      ? qx_cli_viewer_read_scan(engine, library_folder, scan_id, error)
      : broken_without_scan_file(error);
  qx_json* engine_look = NULL;
  if(state != NULL && qx_json_string_is(qx_json_get(state, "state"), "ok")) {
    engine_look = look_of_an_ok_scan(engine, state, &files, error);
  }
  free_files(&files);
  bool has_failed =
    state == NULL || (engine_look == NULL &&
                      qx_json_string_is(qx_json_get(state, "state"), "ok"));
  qx_json* look = NULL;
  if(has_failed == false) {
    look_parts parts = {scan_id, state, engine_look};
    char* text = qx_write_into_new_text(write_look, &parts, error);
    if(text != NULL) look = qx_json_parse(text, strlen(text), error);
    free(text);
  }
  qx_json_free(state);
  qx_json_free(engine_look);
  return look;
}

int32_t qx_cli_viewer_check_scan_id(const char* scan_id, ft_err* error) {
  if(scan_id[0] == '\0' ||
     strchr(scan_id, '/') != NULL ||
     strcmp(scan_id, ".") == 0 ||
     strcmp(scan_id, "..") == 0 ||
     strlen(scan_id) >= QX_CLI_SCAN_FILE_ID_BYTES) {
    return ft_fail(error, "%s: not a scan's name (its folder in scans/)",
                   scan_id);
  }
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

static void list_scans(const char* library_folder, name_listing* scans,
                       name_listing* not_scans) {
  char folder[PATH_BYTES];
  if(join_path(folder, library_folder, SCANS_FOLDER) == false) return;
  DIR* opened = opendir(folder);
  if(opened == NULL) return;
  for(struct dirent* entry = readdir(opened); entry != NULL;
      entry = readdir(opened)) {
    char path[PATH_BYTES];
    char inside[PATH_BYTES];
    if(is_listed_by_the_page(entry->d_name) == false ||
       join_path(path, folder, entry->d_name) == false ||
       join_path(inside, SCANS_FOLDER, entry->d_name) == false) {
      continue;
    }
    if(is_folder(path)) {
      keep_name(scans, entry->d_name);
    } else {
      keep_name(not_scans, inside);
    }
  }
  closedir(opened);
  qsort(scans->names, scans->count, sizeof *scans->names,
        compare_names_for_qsort);
  qsort(not_scans->names, not_scans->count, sizeof *not_scans->names,
        compare_names_for_qsort);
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

static void print_scan(const char* scan_id, const qx_json* look,
                       const qx_json* tiles, bool is_json) {
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, scan_id, 0, NULL},
      {"state", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(look, "state")},
      {"note", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "note")},
      {"bad", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "bad")},
      {"tiles", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "tiles")},
      {"unknown", QX_CLI_FIELD_JSON, NULL, 0, qx_json_get(tiles, "unknown")}};
    qx_cli_print_json_line("scan", fields, sizeof fields / sizeof fields[0]);
    return;
  }
  printf("%s  %s\n", scan_id, qx_cli_text_member_or_empty(tiles, "note"));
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

static int32_t show_scan(ftw* engine, const char* library_folder,
                         const char* scan_id, const library_state* state,
                         bool is_json, ft_err* error) {
  qx_json* look = qx_cli_viewer_look(engine, library_folder, scan_id, error);
  if(look == NULL) return -1;
  const void* parts[] = {look, state};
  char* input = qx_write_into_new_text(write_tiles_input, parts, error);
  qx_json* tiles = NULL;
  if(input != NULL) {
    int status = ftw_library_view_tiles(engine, input, strlen(input));
    tiles = qx_cli_engine_json_answer(engine, status, "library tiles", error);
  }
  free(input);
  if(tiles != NULL) print_scan(scan_id, look, tiles, is_json);
  qx_json_free(look);
  qx_json_free(tiles);
  return tiles != NULL ? 0 : -1;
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
    printf(" (%s: read only, nothing is rendered or written)", state->why);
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
    list_scans(library_folder, &scans, &not_scans);
    if(scans.is_out_of_memory || not_scans.is_out_of_memory) {
      ft_fail(&error, "out of memory");
      result = QX_CLI_EXIT_FAILED;
    }
  }
  if(result == QX_CLI_EXIT_OK) {
    print_library(library_folder, &state, &scans, &not_scans, is_json);
  }
  for(size_t at = scans.count; result == QX_CLI_EXIT_OK && at > 0; at--) {
    if(show_scan(engine, library_folder, scans.names[at - 1], &state, is_json,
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

static int32_t delete_scan(const char* library_folder, const char* scan_id,
                           uint32_t* files_removed, ft_err* error) {
  if(qx_cli_viewer_check_scan_id(scan_id, error) != 0) return -1;
  ftw* engine = ftw_new();
  if(engine == NULL) return ft_fail(error, "out of memory for the engine");
  int32_t result = qx_cli_library_check(library_folder, engine, error);
  ftw_free(engine);
  if(result != 0) return -1;
  char folder[PATH_BYTES];
  if(scan_folder_path(library_folder, scan_id, folder, error) != 0) return -1;
  struct stat seen;
  if(lstat(folder, &seen) != 0 || S_ISDIR(seen.st_mode) == false) {
    return ft_fail(error, "scan %s: not in the library", scan_id);
  }
  return remove_tree(folder, files_removed, error);
}

qx_cli_exit qx_cli_viewer_delete(const char* library_folder,
                                 const char* scan_id, bool is_json) {
  ft_err error = {""};
  uint32_t files_removed = 0;
  if(delete_scan(library_folder, scan_id, &files_removed, &error) != 0) {
    fprintf(stderr, "qx: delete %s: %s\n", scan_id, error.message);
    if(files_removed > 0) {
      fprintf(stderr, "qx: %u file%s deleted before it stopped\n",
              (unsigned)files_removed, files_removed == 1 ? "" : "s");
    }
    return QX_CLI_EXIT_FAILED;
  }
  if(is_json) {
    qx_cli_json_field fields[] = {
      {"id", QX_CLI_FIELD_TEXT, scan_id, 0, NULL},
      {"files", QX_CLI_FIELD_NUMBER, NULL, files_removed, NULL}};
    qx_cli_print_json_line("deleted", fields, sizeof fields / sizeof fields[0]);
  }
  fprintf(stderr, "qx: deleted %s and its %u file%s\n", scan_id,
          (unsigned)files_removed, files_removed == 1 ? "" : "s");
  return QX_CLI_EXIT_OK;
}
