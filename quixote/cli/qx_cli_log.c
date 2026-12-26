/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_log.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ft.h"
#include "qx_log.h"
#include "qx_out.h"

#define FIRST_READ_ROOM_BYTES (64 * 1024)

static uint8_t* read_whole_file_or_null(const char* path, size_t* length,
                                        ft_err* error) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    ft_fail(error, "%s: cannot be read", path);
    return NULL;
  }
  size_t room = FIRST_READ_ROOM_BYTES;
  uint8_t* bytes = malloc(room);
  *length = 0;
  while(bytes != NULL) {
    if(*length == room) {
      uint8_t* larger = room > SIZE_MAX / 2 ? NULL : realloc(bytes, room * 2);
      if(larger == NULL) break;
      bytes = larger;
      room *= 2;
    }
    size_t got = fread(bytes + *length, 1, room - *length, file);
    *length += got;
    if(got == 0) break;
  }
  bool is_whole = bytes != NULL && ferror(file) == 0 && feof(file) != 0;
  fclose(file);
  if(is_whole == false) {
    free(bytes);
    ft_fail(error, "%s: not read", path);
    return NULL;
  }
  return bytes;
}

qx_cli_exit qx_cli_log_print(const char* path) {
  ft_err error = {""};
  size_t length = 0;
  uint8_t* bytes = read_whole_file_or_null(path, &length, &error);
  if(bytes == NULL) {
    fprintf(stderr, "qx: %s\n", error.message);
    return QX_CLI_EXIT_FAILED;
  }
  qx_out lines = {NULL, 0, 0};
  int32_t read = qx_log_read(bytes, length, &lines, &error);
  free(bytes);
  qx_cli_exit result = QX_CLI_EXIT_OK;
  if(read != 0) {
    fprintf(stderr, "qx: %s: %s\n", path, error.message);
    result = QX_CLI_EXIT_FAILED;
  } else if(lines.length > 0 &&
            (fwrite(lines.bytes, 1, lines.length, stdout) != lines.length ||
             fflush(stdout) != 0)) {
    fprintf(stderr, "qx: standard output: not written\n");
    result = QX_CLI_EXIT_FAILED;
  }
  qx_out_free(&lines);
  return result;
}
