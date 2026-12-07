/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_platform.h"

#include <pico/cyw43_arch.h>
#include <pico/rand.h>
#include <pico/time.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "io_scsi_pico.h"
#include "sc_api_reply.h"
#include "sc_pico_log.h"
#include "sc_pico_page.h"
#include "sc_pico_runtime.h"
#include "sc_pico_sancho.h"
#include "sc_pico_store.h"
#include "sc_pico_usb_net.h"
#include "sc_pico_wifi.h"
#include "sc_platform.h"
#include "sc_server.h"

#define STATUS_SCSI_COUNTS_CAPACITY 112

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

static const uint8_t* bytes_of_text(const char* text) {
  return (const uint8_t*)text;
}

static const char* text_of_bytes(const uint8_t* bytes) {
  return (const char*)bytes;
}

static int32_t store_write(void* context, const char* name, const char* bytes,
                           size_t n) {
  (void)context;
  return sc_pico_store_write_pausing_core1(name, bytes_of_text(bytes), n);
}

static void reply_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  uint32_t length = 0;
  const uint8_t* bytes = sc_pico_store_find(name, &length);
  if(bytes == NULL) {
    sc_api_reply_error(reply, 404, "no such file");
    return;
  }
  sc_api_reply_borrowed(reply, 200, "text/plain; charset=utf-8", "no-store",
                        bytes, length);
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
  if(if_none_match[0] != '\0' &&
     strcmp(if_none_match, file->quoted_etag) == 0) {
    sc_api_reply_not_modified(reply, "no-cache", file->quoted_etag);
    return;
  }
  sc_api_reply_borrowed(reply, 200, file->content_type, "no-cache",
                        file->gzipped_bytes, file->gzipped_length);
  sc_api_reply_set_etag(reply, file->quoted_etag);
  reply->head.encoding = "gzip";
}

static const char* borrow_record_mapped_in_flash(void* context,
                                                 const char* name,
                                                 size_t* length_bytes) {
  (void)context;
  uint32_t length = 0;
  const uint8_t* bytes = sc_pico_store_find(name, &length);
  if(bytes == NULL) return NULL;
  *length_bytes = length;
  return text_of_bytes(bytes);
}

static void give_back_nothing_a_mapped_record_needs_no_copy(void* context,
                                                            const char* bytes) {
  (void)context;
  (void)bytes;
}

static int32_t get_signal_dbm_or_0_without_a_station(void) {
  int32_t rssi_dbm = 0;
  if(sc_pico_wifi_addressed_station_or_null() == NULL) return 0;
  if(cyw43_wifi_get_rssi(&cyw43_state, &rssi_dbm) != 0) return 0;
  return rssi_dbm;
}

static void append_status(void* context, char* out, size_t capacity) {
  (void)context;
  char scsi_counts[STATUS_SCSI_COUNTS_CAPACITY];
  io_scsi_pico_write_command_counts(scsi_counts, sizeof scsi_counts);
  snprintf(
    out, capacity,
    "heap free %u, stack core0 %u/%u core1 %u/%u, "
    "https %u in use %u waiting, signal %ld dBm, usb %s, scsi %s",
    (unsigned)sc_pico_heap_free_bytes(),
    (unsigned)sc_pico_core0_stack_peak_bytes(),
    (unsigned)SC_PICO_CORE0_STACK_BYTES,
    (unsigned)sc_pico_core1_stack_peak_bytes(),
    (unsigned)SC_PICO_CORE1_STACK_BYTES,
    (unsigned)sc_server_connections_in_use(sc_pico_sancho_https_server()),
    (unsigned)sc_server_connections_waiting(sc_pico_sancho_https_server()),
    (long)get_signal_dbm_or_0_without_a_station(),
    sc_pico_usb_net_is_up() ? "up" : "down", scsi_counts);
}

static const sc_platform PLATFORM = {
  .now_ms = now_ms,
  .random = read_random,
  .log = log_line,
  .store_write_atomically = store_write,
  .reply_record_no_store_or_404 = reply_record,
  .reply_page_or_404 = reply_page,
  .borrow_record_or_null = borrow_record_mapped_in_flash,
  .give_back_record = give_back_nothing_a_mapped_record_needs_no_copy,
  .set_aside_record_or_null = NULL,
  .wake = sc_pico_runtime_wake,
  .append_status = append_status,
};

const sc_platform* sc_pico_platform(void) { return &PLATFORM; }
