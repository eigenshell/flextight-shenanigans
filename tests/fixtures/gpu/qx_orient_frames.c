/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ftweb.h"
#include "qx_cli_gpu.h"
#include "qx_cli_orient.h"

#define THE_GPU_DID_NOT_OPEN 3
#define PATH_BYTES 4096
#define PRINT_WITH_A_FILM "emulsion = generic-neg\n"

static uint8_t* read_whole_or_null(const char* path, size_t* length_bytes) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return NULL;
  uint8_t* bytes = NULL;
  long length = -1;
  if(fseek(file, 0, SEEK_END) == 0) length = ftell(file);
  if(length >= 0 && fseek(file, 0, SEEK_SET) == 0) {
    bytes = malloc((size_t)length + 1);
  }
  if(bytes != NULL && fread(bytes, 1, (size_t)length, file) != (size_t)length) {
    free(bytes);
    bytes = NULL;
  }
  fclose(file);
  if(bytes != NULL) {
    bytes[length] = 0;
    *length_bytes = (size_t)length;
  }
  return bytes;
}

static uint8_t* read_preview_file(const char* base, const char* ending,
                                  size_t* length_bytes) {
  char path[PATH_BYTES];
  snprintf(path, sizeof path, "%s%s", base, ending);
  return read_whole_or_null(path, length_bytes);
}

static int32_t stream_the_preview(ftw* engine, const char* base,
                                  const char* holders_json_path) {
  size_t raw_bytes = 0, cal_bytes = 0, meta_bytes = 0, holders_bytes = 0;
  uint8_t* raw = read_preview_file(base, ".raw", &raw_bytes);
  uint8_t* cal = read_preview_file(base, ".raw.cal", &cal_bytes);
  uint8_t* meta = read_preview_file(base, ".raw.txt", &meta_bytes);
  uint8_t* holders = read_whole_or_null(holders_json_path, &holders_bytes);
  int32_t result = -1;
  if(raw != NULL &&
     holders != NULL &&
     ftw_holders_load(engine, (const char*)holders, holders_bytes) >= 0 &&
     cal != NULL &&
     meta != NULL &&
     ftw_print_load(engine, PRINT_WITH_A_FILM, strlen(PRINT_WITH_A_FILM)) ==
       0 &&
     ftw_stream_begin(engine, (const unsigned short*)(const void*)cal,
                      cal_bytes, NULL, 0, (const char*)meta, meta_bytes, NULL,
                      0, 0, 1) == 0 &&
     ftw_stream_feed(engine, (const unsigned short*)(const void*)raw,
                     raw_bytes) >= 0 &&
     ftw_stream_end(engine) >= 0) {
    result = 0;
  }
  free(raw);
  free(cal);
  free(meta);
  free(holders);
  return result;
}

int main(int argc, char** argv) {
  if(argc != 4) {
    fprintf(stderr,
            "usage: qx_orient_frames PREVIEW_BASE STAND_IN HOLDERS_JSON\n");
    return 2;
  }
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES];
  ft_err error = {""};
  if(qx_cli_gpu_open(adapter_name, &error) != 0) {
    fprintf(stderr, "%s\n", error.message);
    return THE_GPU_DID_NOT_OPEN;
  }
  ftw* engine = ftw_new();
  size_t stand_in_bytes = 0;
  uint8_t* stand_in = read_whole_or_null(argv[2], &stand_in_bytes);
  int frames[FT_MAX_FRAMES_PER_STRIP];
  for(int n = 0; n < FT_MAX_FRAMES_PER_STRIP; n++) frames[n] = n + 1;
  int32_t result = -1;
  if(stand_in != NULL &&
     stream_the_preview(engine, argv[1], argv[3]) == 0 &&
     ftw_orient_open_stand_in(engine, stand_in, stand_in_bytes) == 0) {
    qx_cli_orient_turn_new_frames(engine, frames, FT_MAX_FRAMES_PER_STRIP);
    printf("%s\n%.*s\n", adapter_name, (int)ftw_out_len(engine),
           (const char*)ftw_out(engine));
    result = 0;
  } else {
    fprintf(stderr, "%s\n", stand_in == NULL ? argv[2] : ftw_error(engine));
  }
  free(stand_in);
  ftw_free(engine);
  qx_cli_gpu_close();
  return result == 0 ? 0 : 1;
}
