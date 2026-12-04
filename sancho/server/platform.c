/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "platform.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/random.h>

#include "control.h"
#include "http.h"
#include "sc_api_reply.h"
#include "sc_platform.h"
#include "task.h"

#define PAGE_PATH_MAX_BYTES 600
#define GETENTROPY_MAX_BYTES 256

static const char* www_directory;

static uint32_t now_ms(void* context) {
  (void)context;
  return control_now_ms();
}

int32_t platform_read_random(uint8_t* bytes, size_t length_bytes) {
  for(size_t done = 0; done < length_bytes; done += GETENTROPY_MAX_BYTES) {
    size_t piece = length_bytes - done;
    if(piece > GETENTROPY_MAX_BYTES) piece = GETENTROPY_MAX_BYTES;
    if(getentropy(bytes + done, piece) != 0) return -1;
  }
  return 0;
}

static int32_t read_random(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  return platform_read_random(bytes, n);
}

static void log_line(void* context, const char* line) {
  (void)context;
  fprintf(stderr, "%s\n", line);
  fflush(stderr);
}

static int32_t store_write(void* context, const char* name, const char* bytes,
                           size_t n) {
  (void)context;
  return task_write_file(name, bytes, n) == 0 ? 0 : -1;
}

static void reply_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  http_reply_file(reply, name);
}

static void reply_page(void* context, sc_api_reply* reply, const char* name,
                       const char* if_none_match) {
  (void)context;
  char path[PAGE_PATH_MAX_BYTES];
  int written = snprintf(path, sizeof path, "%s/%s", www_directory, name);
  if(written < 0 || (size_t)written >= sizeof path) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  http_reply_static(reply, path, if_none_match);
}

static const sc_platform PLATFORM = {
  NULL, now_ms, read_random, log_line, store_write, reply_record, reply_page};

const sc_platform* platform_posix(
  const char* www_directory_outliving_platform) {
  www_directory = www_directory_outliving_platform;
  return &PLATFORM;
}
