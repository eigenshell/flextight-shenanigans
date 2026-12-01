/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_scanner.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_microcode.h"
#include "ft_upload.h"
#include "io_scsi.h"
#include "sancho.h"
#include "sc_api_reply.h"
#include "sc_body.h"
#include "sc_firmware.h"
#include "sc_flash.h"
#include "sc_microcode_store.h"
#include "sc_motion.h"
#include "sc_pico_flash.h"
#include "sc_queue.h"
#include "sc_record.h"
#include "sc_thread.h"
#include "sc_window.h"

#define MESSAGE_CAPACITY 512
#define ERROR_MAX 200
#define JSON_ESCAPED_BYTES_PER_BYTE 6
#define JSON_QUOTES_AND_NUL_BYTES 3
#define ESCAPED_MAX(bytes) \
  (JSON_ESCAPED_BYTES_PER_BYTE * (bytes) + JSON_QUOTES_AND_NUL_BYTES)
#define FIELD_JSON_MAX ESCAPED_MAX(100)
#define STORED_JSON_MAX (FT_SHA256_HEX_BYTES + 2 * FIELD_JSON_MAX + 64)

typedef enum { SCANNER_NONE, SCANNER_LOADER, SCANNER_RUNNING } seen_scanner;

typedef enum { UPLOAD_IDLE, UPLOAD_UPLOADING, UPLOAD_FAILED } upload_state;

typedef enum { OPENED, NOT_ANSWERED, UPLOAD_REFUSED } open_state;

typedef struct executor_only_state {
  io_scanner_handle scanner;
  bool is_lost;
  bool is_cold;
  bool is_quiet;
  open_state last_open;
  char reason[ERROR_MAX];
} executor_only_state;

typedef struct shared_under_lock_state {
  sc_lock lock;
  const ft_microcode_entry* entry;
  bool is_stored;
  bool is_posting;
  seen_scanner scanner;
  upload_state upload;
  char error[ERROR_MAX];
} shared_under_lock_state;

static struct {
  const sc_flash* data;
  sc_message_target message;
  sc_queue* queue;
  sc_events* events_told_outside_lock;
  executor_only_state executor;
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

static void note_scanner(seen_scanner seen) {
  sc_lock_take(&S.shared.lock);
  bool is_new = S.shared.scanner != seen;
  S.shared.scanner = seen;
  sc_lock_give(&S.shared.lock);
  if(is_new) tell_page_microcode_changed();
}

static void set_upload_with_lock_held(upload_state state, const char* error) {
  S.shared.upload = state;
  S.shared.error[0] = '\0';
  if(state == UPLOAD_FAILED && error != NULL)
    snprintf(S.shared.error, sizeof S.shared.error, "%s", error);
}

static void note_upload(upload_state state, const char* error) {
  sc_lock_take(&S.shared.lock);
  set_upload_with_lock_held(state, error);
  sc_lock_give(&S.shared.lock);
  tell_page_microcode_changed();
}

static const sc_message_target* words(void) {
  return S.executor.is_quiet ? NULL : &S.message;
}

static void say(const char* format, ...) {
  if(S.message.function == NULL || S.executor.is_quiet) return;
  char text[MESSAGE_CAPACITY];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  S.message.function(S.message.context, SC_MESSAGE_ERROR, text);
}

static void keep_reason(const char* reason) {
  snprintf(S.executor.reason, sizeof S.executor.reason, "%s", reason);
}

static void fail_upload(const char* reason) {
  keep_reason(reason);
  note_upload(UPLOAD_FAILED, reason);
}

static int32_t upload_microcode(void) {
  say(
    "sancho: the scanner is in its loader (after a power-up): uploading "
    "its microcode\n");
  const uint8_t* image = find_checked_stored_image(NULL);
  if(image == NULL) {
    keep_reason(
      "no microcode to upload: none stored (pick MICROCOD.3XX on "
      "the page)");
    note_upload(UPLOAD_FAILED, S.executor.reason);
    return -1;
  }
  note_upload(UPLOAD_UPLOADING, NULL);
  sc_upload_result result = sc_upload_microcode(
    &S.executor.scanner, image, FT_MICROCODE_BYTES, words(), NULL);
  switch(result) {
    case SC_UPLOAD_DONE:
      say("sancho: microcode running\n");
      note_upload(UPLOAD_IDLE, NULL);
      return 0;
    case SC_UPLOAD_FAILED:
    case SC_UPLOAD_BAD_IMAGE_NOTHING_SENT:
      say("sancho: the microcode upload failed\n");
      fail_upload("the microcode upload failed");
      return -1;
    case SC_UPLOAD_NO_MICROCODE_ANSWER:
      say(
        "sancho: the microcode did not answer within 30 s of the upload. "
        "Power the scanner off (>= 10 s) and on.\n");
      fail_upload(
        "the microcode did not answer within 30 s of the upload: "
        "power the scanner off (10 s or more) and on");
      return -1;
  }
  fail_upload("the microcode upload failed");
  return -1;
}

static void close_scanner(void) {
  if(S.executor.scanner != IO_NO_SCANNER) io_close_scanner(S.executor.scanner);
  S.executor.scanner = IO_NO_SCANNER;
}

static int32_t reopen_uploading_to_a_loader(void) {
  close_scanner();
  S.executor.is_quiet = S.executor.last_open == NOT_ANSWERED;
  S.executor.scanner =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, words()).device_handle;
  if(S.executor.scanner == IO_NO_SCANNER) {
    say("sancho: no scanner answered\n");
    S.executor.is_quiet = false;
    S.executor.last_open = NOT_ANSWERED;
    keep_reason("no scanner answered");
    note_scanner(SCANNER_NONE);
    return -1;
  }
  S.executor.is_quiet = false;
  if(S.executor.last_open == NOT_ANSWERED) {
    say("sancho: a scanner answers again\n");
  }
  uint8_t inquiry[SC_KEPT_INQUIRY_LENGTH];
  int32_t never_negative_inquiry_length = sc_copy_kept_inquiry(inquiry);
  if(ft_is_loader(inquiry, (size_t)never_negative_inquiry_length)) {
    note_scanner(SCANNER_LOADER);
    S.executor.is_quiet = S.executor.last_open == UPLOAD_REFUSED;
    int32_t uploaded = upload_microcode();
    S.executor.is_quiet = false;
    if(uploaded != 0) {
      S.executor.last_open = UPLOAD_REFUSED;
      return -1;
    }
    S.executor.is_cold = true;
  }
  note_scanner(SCANNER_RUNNING);
  S.executor.last_open = OPENED;
  S.executor.is_lost = false;
  return 0;
}

static bool is_ready(void) {
  if(S.executor.is_lost && reopen_uploading_to_a_loader() != 0) return false;
  return true;
}

static uint32_t next_hold(uint32_t hold_ms) {
  bool is_cold = S.executor.is_cold;
  S.executor.is_cold = false;
  if(is_cold && hold_ms < SC_PICO_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS)
    return SC_PICO_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS;
  return hold_ms;
}

static void note_outcome(sc_window_outcome outcome,
                         const sc_task_context* task) {
  bool is_aborted = task->abort_flag_or_null != NULL &&
                    sc_atomic_flag_is_set(task->abort_flag_or_null);
  if(outcome == SC_WINDOW_FAILED && is_aborted == false) {
    S.executor.is_lost = true;
  }
}

static sc_window_outcome scan_window(void* context, const sc_window* window,
                                     int64_t keep_lines, uint32_t hold_ms,
                                     const sc_task_context* task,
                                     sc_scan_result* result) {
  (void)context;
  if(is_ready() == false) {
    memset(result, 0, sizeof *result);
    return SC_WINDOW_FAILED;
  }
  sc_window_outcome outcome = sc_scan_window(
    S.executor.scanner, window, keep_lines, next_hold(hold_ms), task, result);
  note_outcome(outcome, task);
  return outcome;
}

static sc_window_outcome scan_preview(void* context, int64_t keep_lines,
                                      uint32_t hold_ms,
                                      const sc_task_context* task,
                                      sc_scan_result* result) {
  (void)context;
  if(is_ready() == false) {
    memset(result, 0, sizeof *result);
    return SC_WINDOW_FAILED;
  }
  sc_window_outcome outcome = sc_scan_preview(S.executor.scanner, keep_lines,
                                              next_hold(hold_ms), task, result);
  note_outcome(outcome, task);
  return outcome;
}

static int32_t park(void* context, const sc_message_target* message) {
  (void)context;
  if(is_ready() == false) return -1;
  int32_t answer = sc_park(S.executor.scanner, message);
  if(answer != 0) S.executor.is_lost = true;
  return answer;
}

static void first_open_job(void* context) {
  (void)context;
  if(reopen_uploading_to_a_loader() != 0) {
    say("sancho: no scanner yet; each task tries again\n");
  }
}

static void unmute_next_open_messages(void) { S.executor.last_open = OPENED; }

static void bring_up_after_post_job(void* context) {
  (void)context;
  int32_t answer = 0;
  if(S.executor.is_lost) {
    unmute_next_open_messages();
    answer = reopen_uploading_to_a_loader();
  }
  sc_lock_take(&S.shared.lock);
  if(answer == 0) {
    set_upload_with_lock_held(UPLOAD_IDLE, NULL);
  } else {
    set_upload_with_lock_held(UPLOAD_FAILED, S.executor.reason[0] != '\0'
                                               ? S.executor.reason
                                               : "not uploaded");
  }
  sc_lock_give(&S.shared.lock);
  tell_page_microcode_changed();
}

static sc_queue_scanner get_scanner_for_queue(void) {
  sc_queue_scanner scanner;
  memset(&scanner, 0, sizeof scanner);
  scanner.scan_window = scan_window;
  scanner.scan_preview = scan_preview;
  scanner.park = park;
  return scanner;
}

static void find_stored_image(const sc_flash* data, sc_message_target message,
                              sc_events* events_told_outside_lock) {
  memset(&S, 0, sizeof S);
  S.data = data;
  S.message = message;
  S.events_told_outside_lock = events_told_outside_lock;
  S.executor.scanner = IO_NO_SCANNER;
  S.executor.is_lost = true;
  S.executor.last_open = OPENED;
  sc_lock_init(&S.shared.lock, "microcode state", SC_LOCK_HELD_ALONE);
  const ft_microcode_entry* entry = NULL;
  if(find_checked_stored_image(&entry) != NULL) {
    S.shared.is_stored = true;
    S.shared.entry = entry;
    printf("sancho: microcode stored: %s\n", entry->version);
  } else {
    printf("sancho: no microcode stored\n");
  }
}

int32_t sc_pico_scanner_start(const sc_flash* data, sc_message_target message,
                              sc_events* events, sc_queue* queue,
                              const sc_queue_config* queue_config) {
  find_stored_image(data, message, events);
  sc_queue_config config_with_scanner = *queue_config;
  config_with_scanner.scanner = get_scanner_for_queue();
  sc_queue_init(queue, &config_with_scanner);
  S.queue = queue;
  if(sc_queue_post_job(queue, first_open_job, NULL) == false)
    printf("sancho: cannot post the scanner's first open\n");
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
  if(S.shared.upload == UPLOAD_FAILED) {
    sc_body_write_string(S.shared.error, error, sizeof error);
  } else {
    snprintf(error, sizeof error, "null");
  }
  seen_scanner scanner = S.shared.scanner;
  upload_state upload = S.shared.upload;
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
  bool is_busy =
    has_queue_job || S.shared.upload == UPLOAD_UPLOADING || S.shared.is_posting;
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
    printf("sancho: cannot store the microcode\n");
    sc_api_reply_error(reply, 500, "cannot store the microcode");
    return;
  }
  sc_lock_take(&S.shared.lock);
  S.shared.entry = match.entry;
  S.shared.is_stored = true;
  bool is_upload_asked = S.shared.scanner != SCANNER_RUNNING;
  if(is_upload_asked) set_upload_with_lock_held(UPLOAD_UPLOADING, NULL);
  S.shared.is_posting = false;
  sc_lock_give(&S.shared.lock);
  tell_page_microcode_changed();
  printf("sancho: microcode stored, %s\n", match.entry->version);
  if(is_upload_asked &&
     sc_queue_post_job(S.queue, bring_up_after_post_job, NULL) == false) {
    note_upload(UPLOAD_FAILED, "cannot start the upload");
  }
  char stored[STORED_JSON_MAX];
  write_entry(match.entry, stored, sizeof stored);
  sc_api_reply_json(reply, 202, "{\"stored\":%s,\"uploading\":%s}", stored,
                    is_upload_asked ? "true" : "false");
}
