/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_scanner.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_microcode.h"
#include "sancho.h"
#include "sc_api_reply.h"
#include "sc_body.h"
#include "sc_flash.h"
#include "sc_microcode_store.h"
#include "sc_pico_flash.h"
#include "sc_queue.h"
#include "sc_record.h"
#include "sc_scanner.h"
#include "sc_thread.h"

#define ERROR_MAX SC_SCANNER_REASON_BYTES
#define JSON_ESCAPED_BYTES_PER_BYTE 6
#define JSON_QUOTES_AND_NUL_BYTES 3
#define ESCAPED_MAX(bytes) \
  (JSON_ESCAPED_BYTES_PER_BYTE * (bytes) + JSON_QUOTES_AND_NUL_BYTES)
#define FIELD_JSON_MAX ESCAPED_MAX(100)
#define STORED_JSON_MAX (FT_SHA256_HEX_BYTES + 2 * FIELD_JSON_MAX + 64)

typedef struct shared_under_lock_state {
  sc_lock lock;
  const ft_microcode_entry* entry;
  bool is_stored;
  bool is_posting;
  sc_scanner_seen scanner;
  sc_scanner_upload upload;
  char error[ERROR_MAX];
} shared_under_lock_state;

static struct {
  const sc_flash* data;
  sc_queue* queue;
  sc_events* events_told_outside_lock;
  sc_scanner_config scanner_config;
  shared_under_lock_state shared;
} S;

static sc_record get_scanner_section_record(void) {
  sc_record record = {S.data, SC_MICROCODE_STORE_OFFSET,
                      SC_MICROCODE_STORE_COPY_BYTES};
  return record;
}

static const uint8_t* find_checked_stored_image(
  const ft_microcode_entry** entry_or_null) {
  sc_record record = get_scanner_section_record();
  uint32_t at = 0, length = 0;
  if(S.data == NULL || S.data->sector_multiple_region_bytes == 0) return NULL;
  if(sc_record_locate(&record, &at, &length) != SC_RECORD_FOUND) return NULL;
  if(length != FT_MICROCODE_BYTES) return NULL;
  const uint8_t* image = sc_pico_flash_mapped_address(S.data, at);
  ft_microcode_match match = ft_check_microcode(
    image, length, ft_microcode_tested, ft_microcode_tested_count);
  if(match.result != FT_MICROCODE_OK) return NULL;
  if(entry_or_null != NULL) *entry_or_null = match.entry;
  return image;
}

static void tell_page_microcode_changed(void) {
  if(S.events_told_outside_lock != NULL) {
    sc_events_changed(S.events_told_outside_lock, SC_EVENTS_SETUP_MICROCODE);
  }
}

static void note_scanner(void* context, sc_scanner_seen seen) {
  (void)context;
  sc_lock_take(&S.shared.lock);
  bool is_new = S.shared.scanner != seen;
  S.shared.scanner = seen;
  sc_lock_give(&S.shared.lock);
  if(is_new) tell_page_microcode_changed();
}

static void set_upload_with_lock_held(sc_scanner_upload state,
                                      const char* error) {
  S.shared.upload = state;
  S.shared.error[0] = '\0';
  if(state == SC_SCANNER_UPLOAD_FAILED && error != NULL)
    snprintf(S.shared.error, sizeof S.shared.error, "%s", error);
}

static void note_upload(void* context, sc_scanner_upload state,
                        const char* error) {
  (void)context;
  sc_lock_take(&S.shared.lock);
  set_upload_with_lock_held(state, error);
  sc_lock_give(&S.shared.lock);
  tell_page_microcode_changed();
}

static const uint8_t* borrow_checked_stored_image_or_null(
  void* context, char reason[SC_SCANNER_REASON_BYTES]) {
  (void)context;
  (void)reason;
  return find_checked_stored_image(NULL);
}

static void leave_the_image_in_flash(void* context, const uint8_t* image) {
  (void)context;
  (void)image;
}

static void bring_up_after_post_job(void* context) {
  (void)context;
  char reason[SC_SCANNER_REASON_BYTES] = "";
  int32_t answer = sc_scanner_bring_up(reason);
  sc_lock_take(&S.shared.lock);
  if(answer == 0) {
    set_upload_with_lock_held(SC_SCANNER_UPLOAD_IDLE, NULL);
  } else {
    set_upload_with_lock_held(SC_SCANNER_UPLOAD_FAILED,
                              reason[0] != '\0' ? reason : "not uploaded");
  }
  sc_lock_give(&S.shared.lock);
  tell_page_microcode_changed();
}

static sc_scanner_config make_scanner_config(sc_message_target message) {
  sc_scanner_config config;
  memset(&config, 0, sizeof config);
  config.message = message;
  config.image.borrow_or_null = borrow_checked_stored_image_or_null;
  config.image.give_back = leave_the_image_in_flash;
  config.watcher.note_seen = note_scanner;
  config.watcher.note_upload = note_upload;
  return config;
}

static void find_stored_image(const sc_flash* data,
                              sc_events* events_told_outside_lock) {
  memset(&S, 0, sizeof S);
  S.data = data;
  S.events_told_outside_lock = events_told_outside_lock;
  sc_lock_init(&S.shared.lock, "microcode state", SC_LOCK_HELD_ALONE);
  const ft_microcode_entry* entry = NULL;
  if(find_checked_stored_image(&entry) != NULL) {
    S.shared.is_stored = true;
    S.shared.entry = entry;
    printf("microcode stored: %s\n", entry->version);
  } else {
    printf("no microcode stored\n");
  }
}

int32_t sc_pico_scanner_start(const sc_flash* data, sc_message_target message,
                              sc_events* events, sc_queue* queue,
                              const sc_queue_config* queue_config) {
  find_stored_image(data, events);
  S.scanner_config = make_scanner_config(message);
  sc_scanner_init(&S.scanner_config);
  sc_queue_config config_with_scanner = *queue_config;
  config_with_scanner.scanner = sc_scanner_for_queue();
  sc_queue_init(queue, &config_with_scanner);
  S.queue = queue;
  if(sc_scanner_post_first_open(queue) == false)
    printf("cannot post the scanner's first open\n");
  return sc_queue_start(queue);
}

static void write_entry(const ft_microcode_entry* entry, char* out,
                        size_t capacity) {
  char version[FIELD_JSON_MAX], models[FIELD_JSON_MAX];
  sc_body_write_string(entry->version, version, sizeof version);
  sc_body_write_string(entry->models_tested_on, models, sizeof models);
  snprintf(out, capacity, "{\"sha256\":\"%s\",\"version\":%s,\"models\":%s}",
           entry->file_sha256_lower_hex, version, models);
}

void sc_pico_scanner_get_microcode(sc_api_reply* reply) {
  static const char* SCANNERS[] = {"none", "loader", "microcode"};
  static const char* STATES[] = {"idle", "uploading", "failed"};
  char stored[STORED_JSON_MAX];
  char error[ESCAPED_MAX(ERROR_MAX)];
  sc_lock_take(&S.shared.lock);
  if(S.shared.is_stored) {
    write_entry(S.shared.entry, stored, sizeof stored);
  } else {
    snprintf(stored, sizeof stored, "null");
  }
  if(S.shared.upload == SC_SCANNER_UPLOAD_FAILED) {
    sc_body_write_string(S.shared.error, error, sizeof error);
  } else {
    snprintf(error, sizeof error, "null");
  }
  sc_scanner_seen scanner = S.shared.scanner;
  sc_scanner_upload upload = S.shared.upload;
  sc_lock_give(&S.shared.lock);
  sc_api_reply_json(reply, 200,
                    "{\"scanner\":\"%s\",\"stored\":%s,\"state\":\"%s\","
                    "\"error\":%s}",
                    SCANNERS[scanner], stored, STATES[upload], error);
}

static const uint8_t* bytes_of_text(const char* text) {
  return (const uint8_t*)text;
}

static sc_microcode_saved save_while_the_executor_idles(const uint8_t* image,
                                                        size_t image_bytes) {
  ft_microcode_match rechecked_by_the_store;
  return sc_microcode_store_save(S.data, image, (uint32_t)image_bytes,
                                 ft_microcode_tested, ft_microcode_tested_count,
                                 &rechecked_by_the_store);
}

void sc_pico_scanner_store_pausing_core1_and_upload_microcode(
  sc_api_reply* reply, const char* file_body, size_t file_bytes,
  bool has_queue_job) {
  ft_microcode_match match;
  const uint8_t* image = bytes_of_text(file_body);
  match = ft_check_microcode(image, file_bytes, ft_microcode_tested,
                             ft_microcode_tested_count);
  switch(match.result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      sc_api_reply_json(reply, 400, "{\"error\":\"size\",\"size\":%lu}",
                        (unsigned long)file_bytes);
      return;
    case FT_MICROCODE_UNKNOWN:
      sc_api_reply_json(reply, 422, "{\"error\":\"unknown\",\"sha256\":\"%s\"}",
                        match.sha256);
      return;
  }
  sc_lock_take(&S.shared.lock);
  bool is_busy = has_queue_job ||
                 S.shared.upload == SC_SCANNER_UPLOAD_RUNNING ||
                 S.shared.is_posting;
  if(is_busy == false) S.shared.is_posting = true;
  sc_lock_give(&S.shared.lock);
  if(has_queue_job) {
    sc_api_reply_error(reply, 409, "busy: a task is queued or running");
    return;
  }
  if(is_busy) {
    sc_api_reply_error(reply, 409, "busy: the microcode is being uploaded");
    return;
  }
  if(save_while_the_executor_idles(image, file_bytes) != SC_MICROCODE_SAVED) {
    sc_lock_take(&S.shared.lock);
    S.shared.is_posting = false;
    sc_lock_give(&S.shared.lock);
    printf("cannot store the microcode\n");
    sc_api_reply_error(reply, 500, "cannot store the microcode");
    return;
  }
  sc_lock_take(&S.shared.lock);
  S.shared.entry = match.entry;
  S.shared.is_stored = true;
  bool is_upload_asked = S.shared.scanner != SC_SCANNER_SEEN_RUNNING;
  if(is_upload_asked)
    set_upload_with_lock_held(SC_SCANNER_UPLOAD_RUNNING, NULL);
  S.shared.is_posting = false;
  sc_lock_give(&S.shared.lock);
  tell_page_microcode_changed();
  printf("microcode stored, %s\n", match.entry->version);
  if(is_upload_asked &&
     sc_queue_post_job(S.queue, bring_up_after_post_job, NULL) == false) {
    note_upload(NULL, SC_SCANNER_UPLOAD_FAILED, "cannot start the upload");
  }
  char stored[STORED_JSON_MAX];
  write_entry(match.entry, stored, sizeof stored);
  sc_api_reply_json(reply, 202, "{\"stored\":%s,\"uploading\":%s}", stored,
                    is_upload_asked ? "true" : "false");
}
