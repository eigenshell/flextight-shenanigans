/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_dust.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "qx_cli_library.h"

#define PATH_BYTES QX_CLI_LIBRARY_PATH_BYTES
#define DUST_BIN_NAME "dust.bin"
#define THIS_PROGRAM "/proc/self/exe"
#define DUST_BIN_MOST_BYTES (16L << 20)
#define CHECK_BEFORE_THE_GPU_OPENS 1
#define CLEAN 0

static const char* const DUST_BIN_BESIDE_QX[] = {DUST_BIN_NAME,
                                                 "../www/" DUST_BIN_NAME};

static int32_t engine_step(ftw* engine, int status, ft_err* error) {
  if(status >= 0) return 0;
  const char* gpu_failure = qx_cli_gpu_failure_or_empty();
  if(gpu_failure[0] == '\0') return ft_fail(error, "%s", ftw_error(engine));
  return ft_fail(error, "%s (the GPU: %s)", ftw_error(engine), gpu_failure);
}

static bool is_a_file(const char* path) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return false;
  fclose(file);
  return true;
}

static int32_t find_dust_bin(char path[PATH_BYTES], ft_err* error) {
  const char* named = getenv(QX_CLI_DUST_BIN_VARIABLE);
  if(named != NULL && named[0] != '\0') {
    snprintf(path, PATH_BYTES, "%s", named);
    return 0;
  }
  char program[PATH_BYTES - sizeof "/../www/" DUST_BIN_NAME];
  ssize_t length = readlink(THIS_PROGRAM, program, sizeof program - 1);
  if(length > 0) {
    program[length] = '\0';
    char* last_slash = strrchr(program, '/');
    if(last_slash != NULL) *last_slash = '\0';
    for(size_t index = 0;
        index < sizeof DUST_BIN_BESIDE_QX / sizeof DUST_BIN_BESIDE_QX[0];
        index++) {
      snprintf(path, PATH_BYTES, "%s/%s", program, DUST_BIN_BESIDE_QX[index]);
      if(is_a_file(path)) return 0;
    }
  }
  return ft_fail(error,
                 "dust removal: no dust.bin (the dust network) beside qx: "
                 "set %s to it (www/dust.bin in the source tree)",
                 QX_CLI_DUST_BIN_VARIABLE);
}

static uint8_t* read_dust_bin(const char* path, size_t* length_bytes,
                              ft_err* error) {
  FILE* file = fopen(path, "rb");
  long length = -1;
  if(file != NULL && fseek(file, 0, SEEK_END) == 0) length = ftell(file);
  uint8_t* bytes = NULL;
  if(length > 0 &&
     length <= DUST_BIN_MOST_BYTES &&
     fseek(file, 0, SEEK_SET) == 0) {
    bytes = malloc((size_t)length);
  }
  if(bytes != NULL && fread(bytes, 1, (size_t)length, file) != (size_t)length) {
    free(bytes);
    bytes = NULL;
  }
  int saved = errno;
  if(file != NULL) fclose(file);
  if(bytes == NULL) {
    ft_fail(error, "dust removal: %s: %s", path,
            file == NULL ? strerror(saved) : "not read whole");
    return NULL;
  }
  *length_bytes = (size_t)length;
  return bytes;
}

static int32_t open_the_network(ftw* engine, ft_err* error) {
  char path[PATH_BYTES];
  if(find_dust_bin(path, error) != 0) return -1;
  size_t length = 0;
  uint8_t* bytes = read_dust_bin(path, &length, error);
  if(bytes == NULL) return -1;
  int status = ftw_dust_open(engine, bytes, length);
  free(bytes);
  return engine_step(engine, status, error);
}

int32_t qx_cli_dust_open_the_gpu(
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES], ft_err* error) {
  ft_err why = {""};
  if(qx_cli_gpu_open(adapter_name, &why) == 0) return 0;
  return ft_fail(error, "dust removal needs the GPU and %s", why.message);
}

int32_t qx_cli_dust_begin(qx_cli_dust* dust, ftw* engine, int32_t columns,
                          int32_t rows, double ppi, ft_err* error) {
  memset(dust, 0, sizeof *dust);
  dust->engine = engine;
  if(engine_step(
       engine,
       ftw_dust_begin(engine, columns, rows, ppi, CHECK_BEFORE_THE_GPU_OPENS),
       error) != 0 ||
     qx_cli_dust_open_the_gpu(dust->adapter_name, error) != 0 ||
     open_the_network(engine, error) != 0) {
    return -1;
  }
  int handle = ftw_dust_begin(engine, columns, rows, ppi, CLEAN);
  if(engine_step(engine, handle, error) != 0) return -1;
  dust->handle = handle;
  return 0;
}

int32_t qx_cli_dust_push(qx_cli_dust* dust, const uint8_t* rgb16_rows,
                         size_t length_bytes, const uint8_t** cleaned_rows,
                         size_t* cleaned_bytes, ft_err* error) {
  *cleaned_rows = NULL;
  *cleaned_bytes = 0;
  if(dust->handle == QX_CLI_DUST_NO_FRAME) {
    return ft_fail(error, "dust removal: this frame's cleaner is closed");
  }
  if(engine_step(
       dust->engine,
       ftw_dust_rows(dust->engine, dust->handle, rgb16_rows, length_bytes),
       error) != 0) {
    return -1;
  }
  *cleaned_rows = ftw_out(dust->engine);
  *cleaned_bytes = ftw_out_len(dust->engine);
  return 0;
}

int32_t qx_cli_dust_end(qx_cli_dust* dust, ft_err* error) {
  if(dust->handle == QX_CLI_DUST_NO_FRAME) return 0;
  int status = ftw_dust_end(dust->engine, dust->handle);
  dust->handle = QX_CLI_DUST_NO_FRAME;
  return engine_step(dust->engine, status, error);
}

void qx_cli_dust_free(qx_cli_dust* dust) {
  ft_err ignored = {""};
  qx_cli_dust_end(dust, &ignored);
}
