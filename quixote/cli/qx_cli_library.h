/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_LIBRARY_H
#define QX_CLI_LIBRARY_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_text.h"
#include "ftweb.h"
#include "qx_json.h"

#define QX_CLI_LIBRARY_VARIABLE "QX_LIBRARY"
#define QX_CLI_LIBRARY_PATH_BYTES 1024
#define QX_CLI_PLACE_FOLDER_BYTES QX_CLI_LIBRARY_PATH_BYTES
#define QX_CLI_PLACE_ID_BYTES \
  (QX_CLI_PLACE_FOLDER_BYTES + sizeof ".preview1000000000")

typedef struct qx_cli_place {
  char id[QX_CLI_PLACE_ID_BYTES];
  char folder[QX_CLI_PLACE_FOLDER_BYTES];
  char record[32];
  char prefix[16];
  char preview_file[32];
  int32_t preview;
} qx_cli_place;

#define QX_CLI_LIBRARY_FRAME_FILE_FOLDERS 4

typedef struct qx_cli_library_contents {
  int32_t preview;
  qx_json** states;
  uint32_t state_count;
  qx_json* listed[QX_CLI_LIBRARY_FRAME_FILE_FOLDERS];
} qx_cli_library_contents;

int32_t qx_cli_library_init(const char* folder, ftw* engine, ft_err* error);

int32_t qx_cli_library_check(const char* folder, ftw* engine, ft_err* error);

char* qx_cli_library_scan_names_json(const char* folder, ft_err* error);

qx_json* qx_cli_library_listed_names(ftw* engine, const char* folder_path,
                                     ft_err* error);

int32_t qx_cli_library_place(ftw* engine, const char* library, const char* id,
                             qx_cli_place* place, ft_err* error);

int32_t qx_cli_library_place_in_a_new_folder(ftw* engine, const char* library,
                                             const char* folder,
                                             qx_cli_place* place,
                                             ft_err* error);

int32_t qx_cli_library_previews(ftw* engine, const char* library,
                                const char* folder, qx_cli_place** places,
                                uint32_t* count, ft_err* error);

int32_t qx_cli_library_places_named(ftw* engine, const char* library,
                                    const char* name, qx_cli_place** places,
                                    uint32_t* count, ft_err* error);

int32_t qx_cli_library_place_of_frame(ftw* engine, const char* library,
                                      const char* name, int32_t number,
                                      qx_cli_place* place, int32_t* n,
                                      ft_err* error);

int32_t qx_cli_library_read_contents(ftw* engine, const char* library,
                                     const qx_cli_place* place,
                                     bool is_only_the_earlier,
                                     qx_cli_library_contents* contents,
                                     ft_err* error);

void qx_cli_library_write_file_names(const qx_cli_library_contents* contents,
                                     ft_text_buffer* out);

void qx_cli_library_free_contents(qx_cli_library_contents* contents);

int32_t qx_cli_library_first_frame(ftw* engine, const char* library,
                                   const qx_cli_place* place,
                                   const qx_json* scan_or_null,
                                   int32_t* first_frame, ft_err* error);

bool qx_cli_library_has_folder(const char* library, const char* folder);

int32_t qx_cli_library_add_scan(const char* library, const qx_cli_place* place,
                                const char* scan_json, ft_err* error);

int32_t qx_cli_library_write_scan(const char* library,
                                  const qx_cli_place* place,
                                  const char* scan_json, ft_err* error);

char* qx_cli_library_read_scan(const char* library, const qx_cli_place* place,
                               ft_err* error);

qx_json* qx_cli_library_read_state(ftw* engine, const char* library,
                                   const qx_cli_place* place, ft_err* error);

bool qx_cli_library_is_opened_or_say_why(const qx_cli_place* place,
                                         const qx_json* state);

int32_t qx_cli_library_fail_naming_the_record(const qx_cli_place* place,
                                              const char* engine_words,
                                              ft_err* error);

const qx_json* qx_cli_library_frame_or_null(const qx_json* scan, int32_t n);

int32_t qx_cli_library_frame_number_or_0(const qx_json* scan, int32_t n);

int32_t qx_cli_library_scan_file_path(const char* library,
                                      const qx_cli_place* place,
                                      const char* inside_the_scan,
                                      char path[QX_CLI_LIBRARY_PATH_BYTES],
                                      ft_err* error);

#endif
