/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "platform.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "control.h"
#include "http.h"
#include "sc_api_reply.h"
#include "sc_platform.h"
#include "task.h"

/* a page file's path at its longest: --www, '/', the name */
#define PAGE_PATH_MAX 600

/* --www */
static const char* g_www;

static uint32_t now_ms(void* context) {
  (void)context;
  return control_now_ms();
}

static int32_t read_random(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  FILE* file = fopen("/dev/urandom", "rb");
  if(file == NULL) return -1;
  size_t got = fread(bytes, 1, n, file);
  fclose(file);
  return got == n ? 0 : -1;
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
  char path[PAGE_PATH_MAX];
  int written = snprintf(path, sizeof path, "%s/%s", g_www, name);
  if(written < 0 || (size_t)written >= sizeof path) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  http_reply_static(reply, path, if_none_match);
}

/* read-only: the Pico's sits in flash the same way */
static const sc_platform PLATFORM = {
  NULL, now_ms, read_random, log_line, store_write, reply_record, reply_page};

const sc_platform* platform_posix(const char* www) {
  g_www = www;
  return &PLATFORM;
}
