/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_orient.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ft_text.h"
#include "qx_cli_engine.h"
#include "qx_cli_gpu.h"
#include "qx_cli_library.h"
#include "qx_json.h"
#include "qx_text.h"

#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES
#define ORIENT_BIN_NAME "orient.bin"
#define THIS_PROGRAM "/proc/self/exe"
#define ORIENT_BIN_MOST_BYTES (16L << 20)
#define NEW_FRAME_SETTINGS                                           \
  "\"focus_probe\":null,\"dust\":false,\"detail\":{\"nr_sensor\":1," \
  "\"nr_chroma\":2}"

static const char* const ORIENT_BIN_BESIDE_QX[] = {ORIENT_BIN_NAME,
                                                   "../www/" ORIENT_BIN_NAME};

static FILE* open_orient_bin_or_null(void) {
  const char* named = getenv(QX_CLI_ORIENT_BIN_VARIABLE);
  if(named != NULL && named[0] != '\0') return fopen(named, "rb");
  char program[PATH_BYTES - sizeof "/../www/" ORIENT_BIN_NAME];
  ssize_t length = readlink(THIS_PROGRAM, program, sizeof program - 1);
  if(length <= 0) return NULL;
  program[length] = '\0';
  char* last_slash = strrchr(program, '/');
  if(last_slash != NULL) *last_slash = '\0';
  for(size_t index = 0;
      index < sizeof ORIENT_BIN_BESIDE_QX / sizeof ORIENT_BIN_BESIDE_QX[0];
      index++) {
    char path[PATH_BYTES];
    snprintf(path, sizeof path, "%s/%s", program, ORIENT_BIN_BESIDE_QX[index]);
    FILE* file = fopen(path, "rb");
    if(file != NULL) return file;
  }
  return NULL;
}

static uint8_t* read_whole_or_null(FILE* file, size_t* length_bytes) {
  long length = -1;
  if(fseek(file, 0, SEEK_END) == 0) length = ftell(file);
  if(length <= 0 ||
     length > ORIENT_BIN_MOST_BYTES ||
     fseek(file, 0, SEEK_SET) != 0) {
    return NULL;
  }
  uint8_t* bytes = malloc((size_t)length);
  if(bytes != NULL && fread(bytes, 1, (size_t)length, file) != (size_t)length) {
    free(bytes);
    return NULL;
  }
  *length_bytes = (size_t)length;
  return bytes;
}

bool qx_cli_orient_open(ftw* engine) {
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES];
  ft_err ignored = {""};
  if(qx_cli_gpu_open(adapter_name, &ignored) != 0) return false;
  FILE* file = open_orient_bin_or_null();
  if(file == NULL) return false;
  size_t length = 0;
  uint8_t* bytes = read_whole_or_null(file, &length);
  fclose(file);
  if(bytes == NULL) return false;
  const char* stand_in = getenv(QX_CLI_ORIENT_STAND_IN_VARIABLE);
  bool is_stand_in = stand_in != NULL && strcmp(stand_in, "1") == 0;
  bool is_open = (is_stand_in ? ftw_orient_open_stand_in(engine, bytes, length)
                              : ftw_orient_open(engine, bytes, length)) == 0;
  free(bytes);
  return is_open;
}

int32_t qx_cli_orient_turn_new_frames(ftw* engine, const int* frames,
                                      int32_t count) {
  int turned = ftw_orient_preview(engine, frames, count);
  return turned > 0 ? turned : 0;
}

static int32_t read_frame_numbers(ftw* engine, const char* preview_header,
                                  int* frames) {
  qx_json* job =
    ftw_job_json(engine, preview_header, strlen(preview_header)) < 0
      ? NULL
      : qx_cli_engine_json_or_null(engine);
  const qx_json* list = job != NULL ? qx_json_get(job, "frames") : NULL;
  int32_t count = 0;
  for(const qx_json* frame = list != NULL ? list->first : NULL;
      frame != NULL && count < FT_MAX_FRAMES_PER_STRIP; frame = frame->next) {
    const qx_json* n = qx_json_get(frame, "n");
    if(n != NULL && n->type == QX_JSON_NUMBER) frames[count++] = (int)n->number;
  }
  qx_json_free(job);
  return count;
}

static bool is_turned(const qx_json* frame) {
  const qx_json* n = qx_json_get(frame, "n");
  const qx_json* rotate = qx_json_get(frame, "rotate");
  return n != NULL &&
         rotate != NULL &&
         n->type == QX_JSON_NUMBER &&
         rotate->type == QX_JSON_NUMBER &&
         rotate->number != 0;
}

static int32_t write_sync_of_the_turned(const void* context,
                                        ft_text_buffer* out, ft_err* error) {
  (void)error;
  const qx_json* list = context;
  ft_append_text(out, "{\"op\":\"sync\",\"frames\":[");
  bool is_first = true;
  for(const qx_json* frame = list->first; frame != NULL; frame = frame->next) {
    if(is_turned(frame) == false) continue;
    ft_append_format(out,
                     "%s{\"n\":%d," NEW_FRAME_SETTINGS
                     ",\"print\":{\"name\":\"\",\"cmyd\":[0,0,0,0],"
                     "\"tone\":[0,0,0,0],"
                     "\"rotate\":%d}}",
                     is_first ? "" : ",", (int)qx_json_get(frame, "n")->number,
                     (int)qx_json_get(frame, "rotate")->number);
    is_first = false;
  }
  ft_append_text(out, "]}");
  return 0;
}

static char* sync_change_of_the_turned_or_null(ftw* engine) {
  qx_json* said = qx_cli_engine_json_or_null(engine);
  const qx_json* list = said != NULL ? qx_json_get(said, "frames") : NULL;
  char* change =
    list != NULL ? qx_write_into_new_text(write_sync_of_the_turned, list, NULL)
                 : NULL;
  qx_json_free(said);
  return change;
}

int32_t qx_cli_orient_preview_of_a_new_scan(ftw* engine, const char* scan_json,
                                            const char* preview_header,
                                            char** sync_change_or_null) {
  *sync_change_or_null = NULL;
  int frames[FT_MAX_FRAMES_PER_STRIP];
  if(qx_cli_orient_open(engine) == false ||
     ftw_print_open(engine, scan_json, strlen(scan_json)) < 0) {
    return 0;
  }
  int32_t count = read_frame_numbers(engine, preview_header, frames);
  int32_t turned = qx_cli_orient_turn_new_frames(engine, frames, count);
  if(turned > 0)
    *sync_change_or_null = sync_change_of_the_turned_or_null(engine);
  return turned;
}
