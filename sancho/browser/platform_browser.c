/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "platform_browser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

#include "sc_api_reply.h"
#include "sc_fiber.h"
#include "sc_platform.h"
#include "sc_server.h"

#define LOG_LINE_START "ftwebd: "
#define GETENTROPY_MAX_BYTES 256
#define RECORD_TYPE "text/plain; charset=utf-8"
#define NO_SUCH_FILE "no such file"
#define LOG_LINE_BYTES 600

typedef struct record_in_memory {
  const char* name;
  char* bytes_or_null;
  size_t length_bytes;
} record_in_memory;

static record_in_memory g_records[] = {
  {"focus.txt", NULL, 0}, {"dmax.txt", NULL, 0},   {"faulty.txt", NULL, 0},
  {"focusmap", NULL, 0},  {"darklevels", NULL, 0},
};

static const sc_server* g_server_or_null;
static char* g_lent_copy_or_null;
static bool g_is_woken;

static uint32_t now_ms(void* context) {
  (void)context;
  return sc_fiber_now_ms();
}

int32_t platform_browser_read_random(uint8_t* bytes, size_t length_bytes) {
  for(size_t done = 0; done < length_bytes; done += GETENTROPY_MAX_BYTES) {
    size_t piece = length_bytes - done;
    if(piece > GETENTROPY_MAX_BYTES) piece = GETENTROPY_MAX_BYTES;
    if(getentropy(bytes + done, piece) != 0) return -1;
  }
  return 0;
}

int mbedtls_hardware_poll(void* data, unsigned char* output, size_t length,
                          size_t* written_length) {
  (void)data;
  if(platform_browser_read_random(output, length) != 0) return -1;
  *written_length = length;
  return 0;
}

static int32_t read_random(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  return platform_browser_read_random(bytes, n);
}

static void log_line(void* context, const char* line) {
  (void)context;
  fprintf(stderr, LOG_LINE_START "%s\n", line);
  fflush(stderr);
}

static record_in_memory* find_record_or_null(const char* name) {
  for(size_t index = 0; index < sizeof g_records / sizeof g_records[0];
      index++) {
    if(strcmp(g_records[index].name, name) == 0) return &g_records[index];
  }
  return NULL;
}

static char* copy_or_null(const char* bytes, size_t length_bytes) {
  char* copy = malloc(length_bytes + 1);
  if(copy == NULL) return NULL;
  memcpy(copy, bytes, length_bytes);
  copy[length_bytes] = '\0';
  return copy;
}

static int32_t store_write(void* context, const char* name, const char* bytes,
                           size_t n) {
  record_in_memory* record = find_record_or_null(name);
  if(record == NULL) return -1;
  char* copy = copy_or_null(bytes, n);
  if(copy == NULL) {
    char line[LOG_LINE_BYTES];
    snprintf(line, sizeof line, "%s: not kept (out of memory)", name);
    log_line(context, line);
    return -1;
  }
  free(record->bytes_or_null);
  record->bytes_or_null = copy;
  record->length_bytes = n;
  return 0;
}

static void reply_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  const record_in_memory* record = find_record_or_null(name);
  if(record == NULL || record->bytes_or_null == NULL) {
    sc_api_reply_error(reply, 404, NO_SUCH_FILE);
    return;
  }
  char* copy = copy_or_null(record->bytes_or_null, record->length_bytes);
  if(copy == NULL) {
    sc_api_reply_error(reply, 500, "out of memory");
    return;
  }
  sc_api_reply_owned(reply, 200, RECORD_TYPE, "no-store", copy,
                     record->length_bytes, free);
}

static void reply_no_page_the_site_serves_it(void* context, sc_api_reply* reply,
                                             const char* name,
                                             const char* if_none_match) {
  (void)context;
  (void)name;
  (void)if_none_match;
  sc_api_reply_error(reply, 404, NO_SUCH_FILE);
}

static const char* borrow_record(void* context, const char* name,
                                 size_t* length_bytes) {
  (void)context;
  const record_in_memory* record = find_record_or_null(name);
  if(record == NULL ||
     record->bytes_or_null == NULL ||
     g_lent_copy_or_null != NULL) {
    return NULL;
  }
  g_lent_copy_or_null =
    copy_or_null(record->bytes_or_null, record->length_bytes);
  if(g_lent_copy_or_null != NULL) *length_bytes = record->length_bytes;
  return g_lent_copy_or_null;
}

static void give_back_record(void* context, const char* bytes) {
  (void)context;
  if(bytes != g_lent_copy_or_null) return;
  free(g_lent_copy_or_null);
  g_lent_copy_or_null = NULL;
}

static void set_record_aside(void* context, const char* name) {
  record_in_memory* record = find_record_or_null(name);
  if(record == NULL) return;
  free(record->bytes_or_null);
  record->bytes_or_null = NULL;
  record->length_bytes = 0;
  char line[LOG_LINE_BYTES];
  snprintf(line, sizeof line, "%s: dropped (kept in memory only)", name);
  log_line(context, line);
}

static void wake_every_fiber(void* context) {
  (void)context;
  g_is_woken = true;
  sc_fiber_wake_all();
}

void platform_browser_forget_the_wakes(void) { g_is_woken = false; }

bool platform_browser_was_woken(void) { return g_is_woken; }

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
  .reply_page_or_404 = reply_no_page_the_site_serves_it,
  .borrow_record_or_null = borrow_record,
  .give_back_record_or_null = give_back_record,
  .set_aside_record_or_null = set_record_aside,
  .wake = wake_every_fiber,
  .append_status = append_status,
};

void platform_browser_count_the_connections_of(
  const sc_server* server_outliving_the_platform) {
  g_server_or_null = server_outliving_the_platform;
}

const sc_platform* platform_browser(void) { return &PLATFORM; }
