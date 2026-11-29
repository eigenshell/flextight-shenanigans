/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Pico's platform under Sancho's API (sc_platform.h): the boot
 * clock, the TRNG (pico_rand), the log ring, the store's records
 * (sc_pico_store.h, read in place) and the page inside the image
 * (sc_pico_page.h: gzipped, revalidated by ETag). */
#include "sc_pico_platform.h"

#include <pico/rand.h>
#include <pico/time.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_api_reply.h"
#include "sc_pico_log.h"
#include "sc_pico_page.h"
#include "sc_pico_store.h"
#include "sc_platform.h"

static uint32_t now_ms(void* context) {
  (void)context;
  return to_ms_since_boot(get_absolute_time());
}

static int32_t read_random(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  for(size_t at = 0; at < n; at += sizeof(uint32_t)) {
    uint32_t word = get_rand_32();
    size_t take = n - at < sizeof word ? n - at : sizeof word;
    memcpy(bytes + at, &word, take);
  }
  return 0;
}

static void log_line(void* context, const char* line) {
  (void)context;
  sc_pico_log("%s", line);
}

static int32_t store_write(void* context, const char* name, const char* bytes,
                           size_t n) {
  (void)context;
  /* safe: the bytes are a record's, char and uint8_t the same size */
  return sc_pico_store_write(name, (const uint8_t*)bytes, n);
}

static void reply_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  uint32_t length = 0;
  const uint8_t* bytes = sc_pico_store_find(name, &length);
  if(bytes == NULL) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  sc_api_reply_memory(reply, 200, "text/plain; charset=utf-8", "no-store",
                      bytes, length, NULL);
}

static const sc_pico_page_file* find_page(const char* name) {
  for(uint32_t index = 0; index < sc_pico_page_file_count; index++) {
    if(strcmp(sc_pico_page_files[index].name, name) == 0)
      return &sc_pico_page_files[index];
  }
  return NULL;
}

static void reply_page(void* context, sc_api_reply* reply, const char* name,
                       const char* if_none_match) {
  (void)context;
  const sc_pico_page_file* file = find_page(name);
  if(file == NULL) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  if(if_none_match[0] != '\0' && strcmp(if_none_match, file->etag) == 0) {
    sc_api_reply_not_modified(reply, "no-cache", file->etag);
    return;
  }
  sc_api_reply_memory(reply, 200, file->type, "no-cache", file->bytes,
                      file->length, NULL);
  sc_api_reply_set_etag(reply, file->etag);
  /* every file is stored gzipped; every browser the page runs on takes
   * it */
  reply->head.encoding = "gzip";
}

static const sc_platform PLATFORM = {
  NULL, now_ms, read_random, log_line, store_write, reply_record, reply_page};

const sc_platform* sc_pico_platform(void) { return &PLATFORM; }
