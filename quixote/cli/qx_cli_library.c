/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_library.h"

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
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
#define SCAN_FILE "scan.json"
#define BEING_WRITTEN_SUFFIX ".tmp"
#define FOLDER_MODE 0755
#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES
#define LIBRARY_FILE_BYTES_MAX (64 * 1024)
#define SCAN_FILE_BYTES_MAX (16 * 1024 * 1024)

typedef struct names_listing {
  DIR* folder;
} names_listing;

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

static void remove_new_scan_folder(const char* scan_path) {
  static const char* const MADE[] = {"out/thumbs", "out", "raw"};
  char path[PATH_BYTES];
  ft_err ignored = {""};
  if(join_path(path, &ignored, scan_path, SCAN_FILE, NULL) == 0) remove(path);
  for(size_t index = 0; index < sizeof MADE / sizeof MADE[0]; index++) {
    if(join_path(path, &ignored, scan_path, MADE[index], NULL) == 0) {
      rmdir(path);
    }
  }
  rmdir(scan_path);
}

int32_t qx_cli_library_add_scan(const char* folder, const char* scan_id,
                                const char* scan_json, ft_err* error) {
  char scans_path[PATH_BYTES];
  char scan_path[PATH_BYTES];
  if(join_path(scans_path, error, folder, SCANS_FOLDER, NULL) != 0 ||
     join_path(scan_path, error, folder, SCANS_FOLDER, scan_id) != 0 ||
     make_folder(scans_path, true, error) != 0) {
    return -1;
  }
  if(make_folder(scan_path, false, error) != 0) {
    return ft_fail(error, "scan %s: not written: the name is taken", scan_id);
  }
  static const char* const INSIDE[] = {"raw", "out", "out/thumbs"};
  char path[PATH_BYTES];
  int32_t result = 0;
  for(size_t index = 0; result == 0 && index < sizeof INSIDE / sizeof INSIDE[0];
      index++) {
    result = join_path(path, error, scan_path, INSIDE[index], NULL);
    if(result == 0) result = make_folder(path, false, error);
  }
  if(result == 0) result = join_path(path, error, scan_path, SCAN_FILE, NULL);
  if(result == 0) result = write_whole_file(path, scan_json, error);
  if(result != 0) remove_new_scan_folder(scan_path);
  return result;
}

int32_t qx_cli_library_write_scan(const char* folder, const char* scan_id,
                                  const char* scan_json, ft_err* error) {
  char path[PATH_BYTES];
  char scan_path[PATH_BYTES];
  if(join_path(scan_path, error, folder, SCANS_FOLDER, scan_id) != 0 ||
     join_path(path, error, scan_path, SCAN_FILE, NULL) != 0) {
    return -1;
  }
  if(is_folder(scan_path) == false) {
    return ft_fail(error, "scan %s: not written: its folder is gone", scan_id);
  }
  return write_whole_file(path, scan_json, error);
}

char* qx_cli_library_read_scan(const char* folder, const char* scan_id,
                               ft_err* error) {
  char path[PATH_BYTES];
  char scan_path[PATH_BYTES];
  if(join_path(scan_path, error, folder, SCANS_FOLDER, scan_id) != 0 ||
     join_path(path, error, scan_path, SCAN_FILE, NULL) != 0) {
    return NULL;
  }
  size_t length = 0;
  char* text = read_whole_file_or_null(path, SCAN_FILE_BYTES_MAX, &length);
  if(text == NULL)
    ft_fail(error, "scan %s: no readable %s", scan_id, SCAN_FILE);
  return text;
}

int32_t qx_cli_library_scan_file_path(const char* folder, const char* scan_id,
                                      const char* inside_the_scan,
                                      char path[QX_CLI_LIBRARY_PATH_BYTES],
                                      ft_err* error) {
  char scan_path[PATH_BYTES];
  if(join_path(scan_path, error, folder, SCANS_FOLDER, scan_id) != 0) return -1;
  return join_path(path, error, scan_path, inside_the_scan, NULL);
}
