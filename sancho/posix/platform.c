/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "platform.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "control.h"
#include "file_write.h"
#include "http.h"
#include "net_posix.h"
#include "sc_api_reply.h"
#include "sc_platform.h"
#include "sc_server.h"
#include "sc_tls.h"

#define PAGE_PATH_MAX_BYTES 600
#define FILE_LINE_BYTES 600
#define SET_ASIDE_PATH_MAX_BYTES 600
#define SET_ASIDE_SUFFIX ".bad"
#define RECORD_FILE_BYTES_AT_MOST ((off_t)64 * 1024 * 1024)
#define RECORD_FILE_TOO_LARGE "larger than 64 MiB"
#define LOG_LINE_START "ftwebd: "
#define TLS_RECORD_FILE "sancho.tls"

typedef char
  record_file_cap_fits_size_t[RECORD_FILE_BYTES_AT_MOST < SIZE_MAX ? 1 : -1];

typedef struct record_file {
  const char* record;
  const char* file;
  bool could_not_be_read_at_start;
  bool is_only_for_the_owner;
} record_file;

static record_file g_record_files[] = {
  {"focus.txt", "focus.txt", false, false},
  {"dmax.txt", "dmax.txt", false, false},
  {"faulty.txt", "faulty.txt", false, false},
  {"focusmap", "focusmap.txt", false, false},
  {"darklevels", "darklevels.dat", false, false},
  {SC_TLS_RECORD_NAME, NULL, false, true},
};

static const char* www_directory;
static char* g_lent_copy_or_null;
static const sc_server* g_server_or_null;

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
  fprintf(stderr, LOG_LINE_START "%s\n", line);
  fflush(stderr);
}

static record_file* record_named_or_null(const char* name) {
  for(size_t index = 0;
      index < sizeof g_record_files / sizeof g_record_files[0]; index++) {
    if(strcmp(g_record_files[index].record, name) == 0)
      return &g_record_files[index];
  }
  return NULL;
}

static record_file* find_record_file_or_null(const char* name) {
  record_file* record = record_named_or_null(name);
  return record != NULL && record->file != NULL ? record : NULL;
}

static const char* file_of_record_or_null(const char* name) {
  const record_file* record = find_record_file_or_null(name);
  return record != NULL ? record->file : NULL;
}

static int32_t store_write(void* context, const char* name, const char* bytes,
                           size_t n) {
  const record_file* record = find_record_file_or_null(name);
  if(record == NULL) return -1;
  char line[FILE_LINE_BYTES];
  if(record->could_not_be_read_at_start) {
    snprintf(line, sizeof line,
             "%s: not written: it could not be read at start", record->file);
    log_line(context, line);
    return -1;
  }
  int written =
    record->is_only_for_the_owner
      ? file_write_whole_and_sync_only_the_owner_reads(record->file, bytes, n)
      : file_write_whole_and_sync(record->file, bytes, n);
  if(written == 0) return 0;
  snprintf(line, sizeof line, "cannot write %s", record->file);
  log_line(context, line);
  return -1;
}

static void reply_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  const char* file = file_of_record_or_null(name);
  if(file == NULL) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  http_reply_file(reply, file);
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

static void set_record_aside(void* context, const char* name) {
  const char* file = file_of_record_or_null(name);
  if(file == NULL) return;
  char aside[SET_ASIDE_PATH_MAX_BYTES];
  char line[FILE_LINE_BYTES + SET_ASIDE_PATH_MAX_BYTES];
  snprintf(aside, sizeof aside, "%s" SET_ASIDE_SUFFIX, file);
  if(rename(file, aside) != 0) {
    snprintf(line, sizeof line, "cannot rename %s to %s (%s)", file, aside,
             strerror(errno));
  } else {
    snprintf(line, sizeof line, "%s: kept as %s", file, aside);
  }
  log_line(context, line);
}

static void leave_unreadable_record_in_place(void* context, record_file* record,
                                             const char* reason) {
  char line[FILE_LINE_BYTES];
  snprintf(line, sizeof line, "%s: cannot read (%s): left in place",
           record->file, reason);
  log_line(context, line);
  record->could_not_be_read_at_start = true;
}

static size_t bytes_of_a_size_checked_against_the_cap(off_t size) {
  return (size_t)size;
}

static char* read_whole_regular_file_or_null(FILE* file, size_t* length_bytes,
                                             const char** reason) {
  struct stat status;
  if(fstat(fileno(file), &status) != 0) {
    *reason = strerror(errno);
    return NULL;
  }
  if(S_ISREG(status.st_mode) == false) {
    *reason = "not a regular file";
    return NULL;
  }
  if(status.st_size > RECORD_FILE_BYTES_AT_MOST) {
    *reason = RECORD_FILE_TOO_LARGE;
    return NULL;
  }
  size_t length = bytes_of_a_size_checked_against_the_cap(status.st_size);
  char* copy = malloc(length + 1);
  if(copy == NULL) {
    *reason = "out of memory";
    return NULL;
  }
  if(fread(copy, 1, length, file) != length || ferror(file) != 0) {
    free(copy);
    *reason = "a read error";
    return NULL;
  }
  *length_bytes = length;
  return copy;
}

static const char* borrow_record(void* context, const char* name,
                                 size_t* length_bytes) {
  record_file* record = find_record_file_or_null(name);
  if(record == NULL ||
     record->could_not_be_read_at_start ||
     g_lent_copy_or_null != NULL) {
    return NULL;
  }
  FILE* file = fopen(record->file, "rb");
  if(file == NULL) {
    if(errno != ENOENT)
      leave_unreadable_record_in_place(context, record, strerror(errno));
    return NULL;
  }
  const char* reason = NULL;
  char* copy = read_whole_regular_file_or_null(file, length_bytes, &reason);
  fclose(file);
  if(copy == NULL) {
    leave_unreadable_record_in_place(context, record, reason);
    return NULL;
  }
  g_lent_copy_or_null = copy;
  return copy;
}

static void give_back_record(void* context, const char* bytes) {
  (void)context;
  if(bytes != g_lent_copy_or_null) return;
  free(g_lent_copy_or_null);
  g_lent_copy_or_null = NULL;
}

static void append_status(void* context, char* out, size_t capacity) {
  (void)context;
  if(g_server_or_null == NULL) {
    snprintf(out, capacity, "no connections yet");
    return;
  }
  snprintf(out, capacity, "connections %u in use %u waiting",
           (unsigned)sc_server_connections_in_use(g_server_or_null),
           (unsigned)sc_server_connections_waiting(g_server_or_null));
}

static const sc_platform PLATFORM = {
  .now_ms = now_ms,
  .random = read_random,
  .log = log_line,
  .store_write_atomically = store_write,
  .reply_record_no_store_or_404 = reply_record,
  .reply_page_or_404 = reply_page,
  .borrow_record_or_null = borrow_record,
  .give_back_record_or_null = give_back_record,
  .set_aside_record_or_null = set_record_aside,
  .wake = net_posix_wake_hook,
  .append_status = append_status,
};

void platform_posix_count_the_connections_of(
  const sc_server* server_outliving_the_platform) {
  g_server_or_null = server_outliving_the_platform;
}

int32_t platform_posix_keep_the_tls_record_in(const char* directory) {
  record_file* record = record_named_or_null(SC_TLS_RECORD_NAME);
  size_t bytes = strlen(directory) + sizeof "/" TLS_RECORD_FILE;
  char* path = malloc(bytes);
  if(path == NULL) return -1;
  snprintf(path, bytes, "%s/" TLS_RECORD_FILE, directory);
  record->file = path;
  return 0;
}

const sc_platform* platform_posix(
  const char* www_directory_outliving_platform) {
  www_directory = www_directory_outliving_platform;
  return &PLATFORM;
}
