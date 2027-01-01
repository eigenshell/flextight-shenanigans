/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_library.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "qx_cli_engine.h"
#include "qx_json.h"
#include "qx_text.h"

#define LIBRARY_FILE "library.json"
#define SCANS_FOLDER "scans"
#define OLD_RECORD_FILE "scan.json"
#define BEING_WRITTEN_SUFFIX ".tmp"
#define FOLDER_MODE 0755
#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES
#define LIBRARY_FILE_BYTES_MAX (64 * 1024)
#define SCAN_FILE_BYTES_MAX (16 * 1024 * 1024)

typedef struct names_listing {
  DIR* folder;
} names_listing;

typedef struct place_question {
  const char* id;
  bool is_folder;
} place_question;

typedef struct previews_question {
  const char* folder;
  const qx_json* listed_or_null;
} previews_question;

typedef struct engine_words {
  const char* text;
  const char* record;
} engine_words;

static int32_t join_path(char path[PATH_BYTES], ft_err* error,
                         const char* first, const char* second,
                         const char* third_or_null) {
  int written =
    third_or_null == NULL
      ? snprintf(path, PATH_BYTES, "%s/%s", first, second)
      : snprintf(path, PATH_BYTES, "%s/%s/%s", first, second, third_or_null);
  if(written < 0 || written >= PATH_BYTES) {
    return ft_fail(error, "%s/%s: path too long", first, second);
  }
  return 0;
}

static bool is_there(const char* path) {
  struct stat seen;
  return stat(path, &seen) == 0;
}

static bool is_folder(const char* path) {
  struct stat seen;
  return stat(path, &seen) == 0 && S_ISDIR(seen.st_mode);
}

static int32_t make_folder(const char* path, bool may_be_there, ft_err* error) {
  if(mkdir(path, FOLDER_MODE) == 0) return 0;
  if(errno == EEXIST && may_be_there && is_folder(path)) return 0;
  return ft_fail(error, "%s: %s", path, strerror(errno));
}

static int32_t write_whole_file(const char* path, const char* text,
                                ft_err* error) {
  char being_written[PATH_BYTES + sizeof BEING_WRITTEN_SUFFIX];
  snprintf(being_written, sizeof being_written, "%s%s", path,
           BEING_WRITTEN_SUFFIX);
  FILE* file = fopen(being_written, "wb");
  if(file == NULL) return ft_fail(error, "%s: %s", path, strerror(errno));
  size_t length = strlen(text);
  bool is_written = fwrite(text, 1, length, file) == length;
  if(fclose(file) != 0) is_written = false;
  if(is_written == false || rename(being_written, path) != 0) {
    int saved = errno;
    remove(being_written);
    return ft_fail(error, "%s: %s", path, strerror(saved));
  }
  return 0;
}

static char* read_whole_file_or_null(const char* path, size_t bytes_max,
                                     size_t* length) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return NULL;
  char* text = malloc(bytes_max + 1);
  size_t got = 0;
  if(text != NULL) got = fread(text, 1, bytes_max + 1, file);
  fclose(file);
  if(text == NULL || got > bytes_max) {
    free(text);
    return NULL;
  }
  text[got] = '\0';
  *length = got;
  return text;
}

static char* engine_text_or_null(const ftw* engine) {
  size_t length = ftw_out_len(engine);
  char* text = malloc(length + 1);
  if(text == NULL) return NULL;
  memcpy(text, ftw_out(engine), length);
  text[length] = '\0';
  return text;
}

int32_t qx_cli_library_init(const char* folder, ftw* engine, ft_err* error) {
  char library_path[PATH_BYTES];
  char scans_path[PATH_BYTES];
  if(join_path(library_path, error, folder, LIBRARY_FILE, NULL) != 0 ||
     join_path(scans_path, error, folder, SCANS_FOLDER, NULL) != 0 ||
     make_folder(folder, true, error) != 0) {
    return -1;
  }
  if(is_there(library_path)) {
    return ft_fail(error, "%s has a %s already: nothing changed", folder,
                   LIBRARY_FILE);
  }
  if(ftw_library_new(engine) != 0) {
    return ft_fail(error, "library: %s", ftw_error(engine));
  }
  char* library = engine_text_or_null(engine);
  if(library == NULL) return ft_fail(error, "out of memory");
  int32_t result = make_folder(scans_path, true, error);
  if(result == 0) result = write_whole_file(library_path, library, error);
  free(library);
  return result;
}

static int32_t check_library_state(const ftw* engine, const char* folder,
                                   ft_err* error) {
  char* answer = engine_text_or_null(engine);
  if(answer == NULL) return ft_fail(error, "out of memory");
  qx_json* state = qx_json_parse(answer, strlen(answer), NULL);
  free(answer);
  const qx_json* name = qx_json_get(state, "state");
  const qx_json* why = qx_json_get(state, "why");
  int32_t result = 0;
  if(qx_json_string_is(name, "library") == false) {
    result = ft_fail(
      error, "%s: %s: %s", folder,
      name != NULL && name->type == QX_JSON_STRING ? name->string : "broken",
      why != NULL && why->type == QX_JSON_STRING ? why->string : "");
  }
  qx_json_free(state);
  return result;
}

int32_t qx_cli_library_check(const char* folder, ftw* engine, ft_err* error) {
  char library_path[PATH_BYTES];
  char scans_path[PATH_BYTES];
  if(join_path(library_path, error, folder, LIBRARY_FILE, NULL) != 0 ||
     join_path(scans_path, error, folder, SCANS_FOLDER, NULL) != 0) {
    return -1;
  }
  size_t length = 0;
  char* library =
    read_whole_file_or_null(library_path, LIBRARY_FILE_BYTES_MAX, &length);
  if(library == NULL) {
    return ft_fail(error,
                   "%s: not a library (no readable %s): qx library "
                   "init makes one",
                   folder, LIBRARY_FILE);
  }
  int32_t engine_result = ftw_library_state(engine, library, length);
  free(library);
  if(engine_result != 0) {
    return ft_fail(error, "%s: %s", library_path, ftw_error(engine));
  }
  if(check_library_state(engine, folder, error) != 0) return -1;
  if(is_there(scans_path) && is_folder(scans_path) == false) {
    return ft_fail(error, "%s: scans is a file, not a folder", folder);
  }
  return 0;
}

static int32_t write_names(const void* context, ft_text_buffer* buffer,
                           ft_err* error) {
  (void)error;
  const names_listing* listing = context;
  ft_append_text(buffer, "[");
  bool is_first = true;
  if(listing->folder != NULL) {
    rewinddir(listing->folder);
    for(struct dirent* entry = readdir(listing->folder); entry != NULL;
        entry = readdir(listing->folder)) {
      if(strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
        continue;
      }
      if(is_first == false) ft_append_text(buffer, ",");
      qx_json_write_string(entry->d_name, buffer);
      is_first = false;
    }
  }
  ft_append_text(buffer, "]");
  return 0;
}

char* qx_cli_library_scan_names_json(const char* folder, ft_err* error) {
  char scans_path[PATH_BYTES];
  if(join_path(scans_path, error, folder, SCANS_FOLDER, NULL) != 0) {
    return NULL;
  }
  names_listing listing = {opendir(scans_path)};
  char* names = qx_write_into_new_text(write_names, &listing, error);
  if(listing.folder != NULL) closedir(listing.folder);
  return names;
}

static int32_t write_names_as_facts(const void* context, ft_text_buffer* buffer,
                                    ft_err* error) {
  ft_append_text(buffer, "{\"names\":");
  int32_t result = write_names(context, buffer, error);
  ft_append_text(buffer, "}");
  return result;
}

qx_json* qx_cli_library_listed_names(ftw* engine, const char* folder_path,
                                     ft_err* error) {
  names_listing listing = {opendir(folder_path)};
  qx_json* listed = qx_cli_engine_library(
    engine, "listed", write_names_as_facts, &listing, error);
  if(listing.folder != NULL) closedir(listing.folder);
  return listed;
}

static int32_t scan_folder_path(const char* library, const char* folder,
                                char path[PATH_BYTES], ft_err* error) {
  return join_path(path, error, library, SCANS_FOLDER, folder);
}

bool qx_cli_library_has_folder(const char* library, const char* folder) {
  char path[PATH_BYTES];
  ft_err ignored = {""};
  return scan_folder_path(library, folder, path, &ignored) == 0 &&
         is_folder(path);
}

static int32_t take_text(const qx_json* place, const char* key, char* into,
                         size_t into_bytes, ft_err* error) {
  const qx_json* value = qx_json_get(place, key);
  if(value == NULL || value->type != QX_JSON_STRING) {
    return ft_fail(error, "place: no %s", key);
  }
  if(value->string_length >= into_bytes) {
    return ft_fail(error, "place: the %s is too long: %s", key, value->string);
  }
  memcpy(into, value->string, value->string_length + 1);
  return 0;
}

static int32_t take_place(const qx_json* answer, qx_cli_place* place,
                          ft_err* error) {
  memset(place, 0, sizeof *place);
  const qx_json* preview = qx_json_get(answer, "preview");
  if(preview == NULL || preview->type != QX_JSON_NUMBER) {
    return ft_fail(error, "place: no preview");
  }
  place->preview = (int32_t)preview->number;
  if(take_text(answer, "id", place->id, sizeof place->id, error) != 0 ||
     take_text(answer, "folder", place->folder, sizeof place->folder, error) !=
       0 ||
     take_text(answer, "record", place->record, sizeof place->record, error) !=
       0 ||
     take_text(answer, "prefix", place->prefix, sizeof place->prefix, error) !=
       0) {
    return -1;
  }
  return take_text(answer, "preview_file", place->preview_file,
                   sizeof place->preview_file, error);
}

static int32_t write_place_question(const void* context, ft_text_buffer* buffer,
                                    ft_err* error) {
  (void)error;
  const place_question* question = context;
  ft_append_text(buffer, "{\"id\":");
  qx_json_write_string(question->id, buffer);
  ft_append_text(buffer, question->is_folder ? ",\"is_folder\":true}" : "}");
  return 0;
}

static int32_t ask_place(ftw* engine, const char* id, bool is_the_folder,
                         qx_cli_place* place, ft_err* error) {
  place_question question = {id, is_the_folder};
  qx_json* answer = qx_cli_engine_library(engine, "place", write_place_question,
                                          &question, error);
  if(answer == NULL) return -1;
  int32_t result = take_place(answer, place, error);
  qx_json_free(answer);
  return result;
}

int32_t qx_cli_library_place(ftw* engine, const char* library, const char* id,
                             qx_cli_place* place, ft_err* error) {
  if(ask_place(engine, id, false, place, error) != 0) return -1;
  if(strcmp(place->folder, id) == 0 ||
     qx_cli_library_has_folder(library, id) == false) {
    return 0;
  }
  return ask_place(engine, id, true, place, error);
}

static int32_t write_previews_question(const void* context,
                                       ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  const previews_question* question = context;
  ft_append_text(buffer, "{\"folder\":");
  qx_json_write_string(question->folder, buffer);
  ft_append_text(buffer, ",\"names\":");
  const qx_json* names = qx_json_get(question->listed_or_null, "names");
  if(names != NULL) {
    qx_json_write(names, buffer);
  } else {
    ft_append_text(buffer, "[]");
  }
  ft_append_text(buffer, "}");
  return 0;
}

int32_t qx_cli_library_place_in_a_new_folder(ftw* engine, const char* library,
                                             const char* folder,
                                             qx_cli_place* place,
                                             ft_err* error) {
  previews_question question = {folder, NULL};
  qx_json* answer = qx_cli_engine_library(
    engine, "next", write_previews_question, &question, error);
  if(answer == NULL) return -1;
  int32_t result = take_place(answer, place, error);
  qx_json_free(answer);
  if(result == 0 && qx_cli_library_has_folder(library, place->id)) {
    result = ft_fail(error, "another scan folder is named %s", place->id);
  }
  return result;
}

static int32_t check_folder(const char* library, const char* folder,
                            const char* asked_for, ft_err* error) {
  if(qx_cli_library_has_folder(library, folder)) return 0;
  return ft_fail(error, "scan %s: not in the library", asked_for);
}

static int32_t take_places(const qx_json* previews, qx_cli_place* places,
                           uint32_t* count, ft_err* error) {
  for(const qx_json* preview = previews != NULL ? previews->first : NULL;
      preview != NULL; preview = preview->next) {
    if(take_place(preview, &places[*count], error) != 0) return -1;
    (*count)++;
  }
  return 0;
}

int32_t qx_cli_library_previews(ftw* engine, const char* library,
                                const char* folder, qx_cli_place** places,
                                uint32_t* count, ft_err* error) {
  *places = NULL;
  *count = 0;
  char path[PATH_BYTES];
  if(scan_folder_path(library, folder, path, error) != 0 ||
     check_folder(library, folder, folder, error) != 0) {
    return -1;
  }
  qx_json* listed = qx_cli_library_listed_names(engine, path, error);
  if(listed == NULL) return -1;
  previews_question question = {folder, listed};
  qx_json* answer = qx_cli_engine_library(
    engine, "previews", write_previews_question, &question, error);
  qx_json_free(listed);
  if(answer == NULL) return -1;
  const qx_json* previews = qx_json_get(answer, "previews");
  size_t room = previews != NULL && previews->count > 0 ? previews->count : 1;
  *places = malloc(room * sizeof **places);
  int32_t result = *places != NULL ? 0 : ft_fail(error, "out of memory");
  if(result == 0) result = take_places(previews, *places, count, error);
  qx_json_free(answer);
  if(result == 0 && *count == 0) {
    result = ask_place(engine, folder, true, *places, error);
    *count = 1;
  }
  if(result != 0) {
    free(*places);
    *places = NULL;
    *count = 0;
  }
  return result;
}

int32_t qx_cli_library_places_named(ftw* engine, const char* library,
                                    const char* name, qx_cli_place** places,
                                    uint32_t* count, ft_err* error) {
  *places = NULL;
  *count = 0;
  qx_cli_place named;
  if(qx_cli_library_place(engine, library, name, &named, error) != 0) return -1;
  if(strcmp(named.folder, name) == 0) {
    return qx_cli_library_previews(engine, library, name, places, count, error);
  }
  if(check_folder(library, named.folder, name, error) != 0) return -1;
  *places = malloc(sizeof **places);
  if(*places == NULL) return ft_fail(error, "out of memory");
  **places = named;
  *count = 1;
  return 0;
}

static const qx_json* first_of(const qx_json* list) {
  return list != NULL && list->type == QX_JSON_ARRAY ? list->first : NULL;
}

static const qx_json* frame_with_number_or_null(const qx_json* scan,
                                                const char* key,
                                                int32_t number) {
  for(const qx_json* entry = first_of(qx_json_get(scan, "frames"));
      entry != NULL; entry = entry->next) {
    const qx_json* own = qx_json_get(entry, key);
    if(own != NULL && own->type == QX_JSON_NUMBER && own->number == number) {
      return entry;
    }
  }
  return NULL;
}

int32_t qx_cli_library_place_of_frame(ftw* engine, const char* library,
                                      const char* name, int32_t number,
                                      qx_cli_place* place, int32_t* n,
                                      ft_err* error) {
  qx_cli_place* places = NULL;
  uint32_t count = 0;
  if(qx_cli_library_places_named(engine, library, name, &places, &count,
                                 error) != 0) {
    return -1;
  }
  bool is_found = false;
  int32_t result = 0;
  for(uint32_t index = 0; result == 0 && index < count; index++) {
    qx_json* state =
      qx_cli_library_read_state(engine, library, &places[index], error);
    if(state == NULL) {
      result = -1;
    } else if(qx_cli_library_is_opened_or_say_why(&places[index], state) &&
              is_found == false) {
      const qx_json* entry =
        frame_with_number_or_null(qx_json_get(state, "scan"), "number", number);
      is_found = entry != NULL;
      if(is_found) {
        *place = places[index];
        *n = (int32_t)qx_json_get(entry, "n")->number;
      }
    }
    qx_json_free(state);
  }
  free(places);
  if(result == 0 && is_found == false) {
    result = ft_fail(error, "scan %s: no frame %d", name, (int)number);
  }
  return result;
}

static const char* const FRAME_FILE_FOLDERS[QX_CLI_LIBRARY_FRAME_FILE_FOLDERS] =
  {"", "raw/", "out/", "out/thumbs/"};

static void write_comma_unless_first(bool* is_first, ft_text_buffer* buffer) {
  if(*is_first == false) ft_append_text(buffer, ",");
  *is_first = false;
}

static void write_paths_in(const qx_json* listed, const char* inside_folder,
                           bool* is_first, ft_text_buffer* buffer) {
  for(const qx_json* name = first_of(qx_json_get(listed, "names"));
      name != NULL; name = name->next) {
    char path[PATH_BYTES];
    if(name->type != QX_JSON_STRING) continue;
    int written =
      snprintf(path, sizeof path, "%s%s", inside_folder, name->string);
    if(written < 0 || written >= (int)sizeof path) continue;
    write_comma_unless_first(is_first, buffer);
    qx_json_write_string(path, buffer);
  }
}

void qx_cli_library_write_file_names(const qx_cli_library_contents* contents,
                                     ft_text_buffer* out) {
  ft_append_text(out, "[");
  bool is_first = true;
  for(uint32_t index = 0; index < QX_CLI_LIBRARY_FRAME_FILE_FOLDERS; index++) {
    write_paths_in(contents->listed[index], FRAME_FILE_FOLDERS[index],
                   &is_first, out);
  }
  ft_append_text(out, "]");
}

static int32_t write_first_frame_question(const void* context,
                                          ft_text_buffer* buffer,
                                          ft_err* error) {
  (void)error;
  const qx_cli_library_contents* contents = context;
  ft_append_format(buffer, "{\"preview\":%d,\"frames\":[",
                   (int)contents->preview);
  bool is_first = true;
  for(uint32_t index = 0; index < contents->state_count; index++) {
    const qx_json* scan = qx_json_get(contents->states[index], "scan");
    for(const qx_json* frame = first_of(qx_json_get(scan, "frames"));
        frame != NULL; frame = frame->next) {
      static const char* const KEYS[] = {"n", "number"};
      for(size_t key = 0; key < sizeof KEYS / sizeof KEYS[0]; key++) {
        const qx_json* value = qx_json_get(frame, KEYS[key]);
        if(value == NULL || value->type != QX_JSON_NUMBER) continue;
        write_comma_unless_first(&is_first, buffer);
        qx_json_write(value, buffer);
      }
    }
  }
  ft_append_text(buffer, "],\"names\":");
  qx_cli_library_write_file_names(contents, buffer);
  ft_append_text(buffer, "}");
  return 0;
}

static int32_t read_other_previews(ftw* engine, const char* library,
                                   const qx_cli_place* place,
                                   bool is_only_the_earlier,
                                   qx_cli_library_contents* contents,
                                   ft_err* error) {
  qx_cli_place* places = NULL;
  uint32_t count = 0;
  if(qx_cli_library_previews(engine, library, place->folder, &places, &count,
                             error) != 0) {
    return -1;
  }
  contents->states = calloc(count, sizeof *contents->states);
  int32_t result =
    contents->states != NULL ? 0 : ft_fail(error, "out of memory");
  for(uint32_t index = 0; result == 0 && index < count; index++) {
    bool is_later = places[index].preview > place->preview;
    if(places[index].preview == place->preview ||
       (is_only_the_earlier && is_later)) {
      continue;
    }
    qx_json* state =
      qx_cli_library_read_state(engine, library, &places[index], error);
    if(state == NULL) {
      result = -1;
    } else {
      contents->states[contents->state_count++] = state;
    }
  }
  free(places);
  return result;
}

static int32_t list_frame_files(ftw* engine, const char* library,
                                const qx_cli_place* place,
                                qx_cli_library_contents* contents,
                                ft_err* error) {
  for(uint32_t index = 0; index < QX_CLI_LIBRARY_FRAME_FILE_FOLDERS; index++) {
    char path[PATH_BYTES];
    if(qx_cli_library_scan_file_path(library, place, FRAME_FILE_FOLDERS[index],
                                     path, error) != 0) {
      return -1;
    }
    contents->listed[index] = qx_cli_library_listed_names(engine, path, error);
    if(contents->listed[index] == NULL) return -1;
  }
  return 0;
}

int32_t qx_cli_library_read_contents(ftw* engine, const char* library,
                                     const qx_cli_place* place,
                                     bool is_only_the_earlier,
                                     qx_cli_library_contents* contents,
                                     ft_err* error) {
  memset(contents, 0, sizeof *contents);
  contents->preview = place->preview;
  if(read_other_previews(engine, library, place, is_only_the_earlier, contents,
                         error) == 0 &&
     list_frame_files(engine, library, place, contents, error) == 0) {
    return 0;
  }
  qx_cli_library_free_contents(contents);
  return -1;
}

void qx_cli_library_free_contents(qx_cli_library_contents* contents) {
  for(uint32_t index = 0; index < contents->state_count; index++) {
    qx_json_free(contents->states[index]);
  }
  for(uint32_t index = 0; index < QX_CLI_LIBRARY_FRAME_FILE_FOLDERS; index++) {
    qx_json_free(contents->listed[index]);
  }
  free(contents->states);
  memset(contents, 0, sizeof *contents);
}

static int32_t ask_first_frame(ftw* engine,
                               const qx_cli_library_contents* contents,
                               int32_t* first_frame, ft_err* error) {
  qx_json* answer = qx_cli_engine_library(
    engine, "first_frame", write_first_frame_question, contents, error);
  if(answer == NULL) return -1;
  const qx_json* number = qx_json_get(answer, "first_frame");
  int32_t result = 0;
  if(number == NULL || number->type != QX_JSON_NUMBER) {
    result = ft_fail(error, "first frame: not a number");
  } else {
    *first_frame = (int32_t)number->number;
  }
  qx_json_free(answer);
  return result;
}

int32_t qx_cli_library_first_frame(ftw* engine, const char* library,
                                   const qx_cli_place* place,
                                   const qx_json* scan_or_null,
                                   int32_t* first_frame, ft_err* error) {
  const qx_json* recorded = qx_json_get(scan_or_null, "first_frame");
  *first_frame = 1;
  if(place->preview == 1) return 0;
  if(recorded != NULL && recorded->type == QX_JSON_NUMBER) {
    *first_frame = (int32_t)recorded->number;
    return 0;
  }
  qx_cli_library_contents contents;
  if(qx_cli_library_read_contents(engine, library, place, true, &contents,
                                  error) != 0) {
    return -1;
  }
  int32_t result = ask_first_frame(engine, &contents, first_frame, error);
  qx_cli_library_free_contents(&contents);
  return result;
}

static void remove_new_scan_folder(const char* scan_path, const char* record) {
  static const char* const MADE[] = {"out/thumbs", "out", "raw"};
  char path[PATH_BYTES];
  ft_err ignored = {""};
  if(join_path(path, &ignored, scan_path, record, NULL) == 0) remove(path);
  for(size_t index = 0; index < sizeof MADE / sizeof MADE[0]; index++) {
    if(join_path(path, &ignored, scan_path, MADE[index], NULL) == 0) {
      rmdir(path);
    }
  }
  rmdir(scan_path);
}

int32_t qx_cli_library_add_scan(const char* library, const qx_cli_place* place,
                                const char* scan_json, ft_err* error) {
  char scans_path[PATH_BYTES];
  char scan_path[PATH_BYTES];
  if(join_path(scans_path, error, library, SCANS_FOLDER, NULL) != 0 ||
     scan_folder_path(library, place->folder, scan_path, error) != 0 ||
     make_folder(scans_path, true, error) != 0) {
    return -1;
  }
  if(make_folder(scan_path, false, error) != 0) {
    return ft_fail(error, "scan %s: not written: the name is taken",
                   place->folder);
  }
  static const char* const INSIDE[] = {"raw", "out", "out/thumbs"};
  char path[PATH_BYTES];
  int32_t result = 0;
  for(size_t index = 0; result == 0 && index < sizeof INSIDE / sizeof INSIDE[0];
      index++) {
    result = join_path(path, error, scan_path, INSIDE[index], NULL);
    if(result == 0) result = make_folder(path, false, error);
  }
  if(result == 0)
    result = join_path(path, error, scan_path, place->record, NULL);
  if(result == 0) result = write_whole_file(path, scan_json, error);
  if(result != 0) remove_new_scan_folder(scan_path, place->record);
  return result;
}

int32_t qx_cli_library_write_scan(const char* library,
                                  const qx_cli_place* place,
                                  const char* scan_json, ft_err* error) {
  char path[PATH_BYTES];
  if(qx_cli_library_scan_file_path(library, place, place->record, path,
                                   error) != 0) {
    return -1;
  }
  if(qx_cli_library_has_folder(library, place->folder) == false) {
    return ft_fail(error, "scan %s: not written: its folder is gone",
                   place->id);
  }
  return write_whole_file(path, scan_json, error);
}

char* qx_cli_library_read_scan(const char* library, const qx_cli_place* place,
                               ft_err* error) {
  char path[PATH_BYTES];
  if(qx_cli_library_scan_file_path(library, place, place->record, path,
                                   error) != 0) {
    return NULL;
  }
  size_t length = 0;
  char* text = read_whole_file_or_null(path, SCAN_FILE_BYTES_MAX, &length);
  if(text == NULL) {
    ft_fail(error, "scan %s: no readable %s", place->id, place->record);
  }
  return text;
}

static int32_t write_words_naming_the_record(const void* context,
                                             ft_text_buffer* buffer,
                                             ft_err* error) {
  (void)error;
  const engine_words* words = context;
  const char* named = strstr(words->text, OLD_RECORD_FILE);
  if(named == NULL) {
    ft_append_text(buffer, words->text);
    return 0;
  }
  ft_append_format(buffer, "%.*s%s", (int)(named - words->text), words->text,
                   words->record);
  ft_append_text(buffer, named + strlen(OLD_RECORD_FILE));
  return 0;
}

int32_t qx_cli_library_fail_naming_the_record(const qx_cli_place* place,
                                              const char* engine_words_said,
                                              ft_err* error) {
  engine_words words = {engine_words_said, place->record};
  char* text =
    qx_write_into_new_text(write_words_naming_the_record, &words, error);
  if(text == NULL) return -1;
  ft_fail(error, "%s", text);
  free(text);
  return -1;
}

static int32_t write_unreadable_state(const void* context,
                                      ft_text_buffer* buffer, ft_err* error) {
  (void)error;
  const qx_cli_place* place = context;
  ft_append_format(buffer,
                   "{\"state\":\"broken\",\"why\":\"%s cannot be read\","
                   "\"scan\":null}",
                   place->record);
  return 0;
}

static qx_json* new_unreadable_state(const qx_cli_place* place, ft_err* error) {
  char* text = qx_write_into_new_text(write_unreadable_state, place, error);
  if(text == NULL) return NULL;
  qx_json* state = qx_json_parse(text, strlen(text), error);
  free(text);
  return state;
}

static int32_t write_text_value(const void* context, ft_text_buffer* buffer,
                                ft_err* error) {
  (void)error;
  qx_json_write_string(context, buffer);
  return 0;
}

static qx_json* new_text_value(const char* text, ft_err* error) {
  char* quoted = qx_write_into_new_text(write_text_value, text, error);
  if(quoted == NULL) return NULL;
  qx_json* value = qx_json_parse(quoted, strlen(quoted), error);
  free(quoted);
  return value;
}

static qx_json* name_the_record_in(qx_json* state, const qx_cli_place* place,
                                   ft_err* error) {
  const qx_json* why = qx_json_get(state, "why");
  bool names_a_record = why != NULL &&
                        why->type == QX_JSON_STRING &&
                        strstr(why->string, OLD_RECORD_FILE) != NULL;
  if(names_a_record == false || strcmp(place->record, OLD_RECORD_FILE) == 0) {
    return state;
  }
  engine_words words = {why->string, place->record};
  char* named =
    qx_write_into_new_text(write_words_naming_the_record, &words, error);
  qx_json* value = named != NULL ? new_text_value(named, error) : NULL;
  free(named);
  if(value != NULL && qx_json_set(state, "why", value) == 0) return state;
  qx_json_free(state);
  ft_fail(error, "out of memory");
  return NULL;
}

qx_json* qx_cli_library_read_state(ftw* engine, const char* library,
                                   const qx_cli_place* place, ft_err* error) {
  char path[PATH_BYTES];
  if(check_folder(library, place->folder, place->id, error) != 0 ||
     qx_cli_library_scan_file_path(library, place, place->record, path,
                                   error) != 0) {
    return NULL;
  }
  qx_json* state = NULL;
  if(is_there(path) == false) {
    state = qx_cli_engine_library(engine, "missing", qx_cli_engine_write_text,
                                  "{}", error);
  } else {
    ft_err ignored = {""};
    char* text = qx_cli_library_read_scan(library, place, &ignored);
    if(text == NULL) return new_unreadable_state(place, error);
    int status = ftw_scan_state(engine, text, strlen(text));
    free(text);
    state = qx_cli_engine_json_answer(engine, status, "scan state", error);
  }
  return state != NULL ? name_the_record_in(state, place, error) : NULL;
}

bool qx_cli_library_is_opened_or_say_why(const qx_cli_place* place,
                                         const qx_json* state) {
  if(qx_json_string_is(qx_json_get(state, "state"), "ok")) return true;
  const qx_json* name = qx_json_get(state, "state");
  const qx_json* why = qx_json_get(state, "why");
  fprintf(
    stderr, "qx: scan %s: %s: %s\n", place->id,
    name != NULL && name->type == QX_JSON_STRING ? name->string : "broken",
    why != NULL && why->type == QX_JSON_STRING ? why->string : "");
  return false;
}

const qx_json* qx_cli_library_frame_or_null(const qx_json* scan, int32_t n) {
  return frame_with_number_or_null(scan, "n", n);
}

int32_t qx_cli_library_frame_number_or_0(const qx_json* scan, int32_t n) {
  const qx_json* number =
    qx_json_get(qx_cli_library_frame_or_null(scan, n), "number");
  return number != NULL && number->type == QX_JSON_NUMBER
           ? (int32_t)number->number
           : 0;
}

int32_t qx_cli_library_scan_file_path(const char* library,
                                      const qx_cli_place* place,
                                      const char* inside_the_scan,
                                      char path[QX_CLI_LIBRARY_PATH_BYTES],
                                      ft_err* error) {
  char scan_path[PATH_BYTES];
  if(scan_folder_path(library, place->folder, scan_path, error) != 0) return -1;
  return join_path(path, error, scan_path, inside_the_scan, NULL);
}
