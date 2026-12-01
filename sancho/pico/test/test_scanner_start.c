/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_microcode.h"
#include "io_scsi.h"
#include "sancho.h"
#include "sc_api_reply.h"
#include "sc_body.h"
#include "sc_events.h"
#include "sc_firmware.h"
#include "sc_microcode_store.h"
#include "sc_motion.h"
#include "sc_pico_flash.h"
#include "sc_pico_scanner.h"
#include "sc_queue.h"
#include "sc_record.h"
#include "sc_thread.h"
#include "sc_window.h"
#include "test/ftest.h"

#define STEPS_MAX 8
#define REPLY_TEXT_BYTES 512

typedef enum {
  STEP_RECORD_LOCATED,
  STEP_QUEUE_MADE,
  STEP_JOB_POSTED,
  STEP_QUEUE_STARTED
} start_step;

static start_step steps[STEPS_MAX];
static uint32_t step_count;
static bool is_image_stored;
static bool is_scanner_in_queue_config;
static sc_queue_job_function* posted_job;
static char reply_text[REPLY_TEXT_BYTES];
static uint8_t stored_image[FT_MICROCODE_BYTES];

const ft_microcode_entry ft_microcode_tested[] = {
  {"00", "3.0.test", "Precision II"}};
const uint32_t ft_microcode_tested_count = 1;

static void note_step(start_step step) {
  CHECK(step_count < STEPS_MAX);
  steps[step_count++] = step;
}

sc_record_found sc_record_locate(const sc_record* record,
                                 uint32_t* payload_offset_in_region_or_0,
                                 uint32_t* payload_bytes_or_0) {
  (void)record;
  note_step(STEP_RECORD_LOCATED);
  if(is_image_stored == false) return SC_RECORD_EMPTY;
  *payload_offset_in_region_or_0 = 0;
  *payload_bytes_or_0 = FT_MICROCODE_BYTES;
  return SC_RECORD_FOUND;
}

const uint8_t* sc_pico_flash_mapped_address(const sc_flash* flash,
                                            uint32_t offset) {
  (void)flash;
  return stored_image + offset;
}

ft_microcode_match ft_check_microcode(const uint8_t* file_bytes_or_null,
                                      size_t file_length_bytes,
                                      const ft_microcode_entry* known_list,
                                      uint32_t known_count) {
  (void)known_count;
  ft_microcode_match match;
  memset(&match, 0, sizeof match);
  bool is_stored_image = file_bytes_or_null == stored_image &&
                         file_length_bytes == FT_MICROCODE_BYTES;
  match.result = is_stored_image ? FT_MICROCODE_OK : FT_MICROCODE_UNKNOWN;
  match.entry = is_stored_image ? &known_list[0] : NULL;
  return match;
}

void sc_queue_init(sc_queue* queue, const sc_queue_config* config) {
  memset(queue, 0, sizeof *queue);
  queue->config = *config;
  is_scanner_in_queue_config = config->scanner.scan_window != NULL &&
                               config->scanner.scan_preview != NULL &&
                               config->scanner.park != NULL;
  note_step(STEP_QUEUE_MADE);
}

bool sc_queue_post_job(sc_queue* queue, sc_queue_job_function* function,
                       void* context) {
  (void)queue;
  (void)context;
  posted_job = function;
  note_step(STEP_JOB_POSTED);
  return true;
}

int32_t sc_queue_start(sc_queue* queue) {
  (void)queue;
  note_step(STEP_QUEUE_STARTED);
  return 0;
}

void sc_api_reply_json(sc_api_reply* reply, int code, const char* printf_format,
                       ...) {
  (void)reply;
  (void)code;
  va_list arguments;
  va_start(arguments, printf_format);
  vsnprintf(reply_text, sizeof reply_text, printf_format, arguments);
  va_end(arguments);
}

void sc_api_reply_error(sc_api_reply* reply, int code, const char* message) {
  (void)reply;
  (void)code;
  snprintf(reply_text, sizeof reply_text, "%s", message);
}

int32_t sc_body_write_string(const char* text, char* out, size_t capacity) {
  snprintf(out, capacity, "\"%s\"", text);
  return 0;
}

void sc_lock_init(sc_lock* lock, const char* name, sc_lock_nesting nesting) {
  (void)lock;
  (void)name;
  (void)nesting;
}

void sc_lock_take(sc_lock* lock) { (void)lock; }

void sc_lock_give(sc_lock* lock) { (void)lock; }

uint64_t sc_events_changed(sc_events* events, sc_events_part part) {
  (void)events;
  (void)part;
  return 0;
}

bool ft_is_loader(const uint8_t* inquiry_data, size_t inquiry_length_bytes) {
  (void)inquiry_data;
  (void)inquiry_length_bytes;
  return false;
}

void io_close_scanner(io_scanner_handle device) { (void)device; }

scanner_info sc_find_and_open_scanner(
  sc_connect_mode mode, sc_inquiry_report* report_or_null,
  const sc_message_target* told_unopenable_candidates_or_null) {
  (void)mode;
  (void)report_or_null;
  (void)told_unopenable_candidates_or_null;
  scanner_info info;
  memset(&info, 0, sizeof info);
  info.device_handle = IO_NO_SCANNER;
  return info;
}

int32_t sc_copy_kept_inquiry(uint8_t response_out[SC_KEPT_INQUIRY_LENGTH]) {
  (void)response_out;
  return 0;
}

sc_upload_result sc_upload_microcode(io_scanner_handle* scanner_reopened,
                                     const uint8_t* image_or_null,
                                     size_t length,
                                     const sc_message_target* message_or_null,
                                     sc_inquiry_report* report) {
  (void)scanner_reopened;
  (void)image_or_null;
  (void)length;
  (void)message_or_null;
  (void)report;
  return SC_UPLOAD_FAILED;
}

sc_microcode_saved sc_microcode_store_save(const sc_flash* flash,
                                           const uint8_t* image,
                                           uint32_t length,
                                           const ft_microcode_entry* known,
                                           uint32_t known_count,
                                           ft_microcode_match* match_out) {
  (void)flash;
  (void)image;
  (void)length;
  (void)known;
  (void)known_count;
  (void)match_out;
  return SC_MICROCODE_SAVE_FAILED;
}

int32_t sc_park(io_scanner_handle scanner, const sc_message_target* message) {
  (void)scanner;
  (void)message;
  return 0;
}

sc_window_outcome sc_scan_window(io_scanner_handle scanner,
                                 const sc_window* window, int64_t keep_lines,
                                 uint32_t hold_ms,
                                 const sc_task_context* context,
                                 sc_scan_result* result) {
  (void)scanner;
  (void)window;
  (void)keep_lines;
  (void)hold_ms;
  (void)context;
  (void)result;
  return SC_WINDOW_FAILED;
}

sc_window_outcome sc_scan_preview(io_scanner_handle scanner, int64_t keep_lines,
                                  uint32_t hold_ms,
                                  const sc_task_context* context,
                                  sc_scan_result* result) {
  (void)scanner;
  (void)keep_lines;
  (void)hold_ms;
  (void)context;
  (void)result;
  return SC_WINDOW_FAILED;
}

static void start_once(bool is_stored) {
  static sc_flash data_partition;
  static sc_events events;
  static sc_queue queue;
  data_partition.sector_multiple_region_bytes = 1u << 20;
  is_image_stored = is_stored;
  step_count = 0;
  posted_job = NULL;
  sc_message_target message;
  memset(&message, 0, sizeof message);
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  CHECK(sc_pico_scanner_start(&data_partition, message, &events, &queue,
                              &config) == 0);
}

static void get_microcode_state(void) {
  sc_api_reply reply;
  memset(&reply, 0, sizeof reply);
  reply_text[0] = '\0';
  sc_pico_scanner_get_microcode(&reply);
}

static void test_the_first_open_is_posted_after_the_stored_image_is_found(
  void) {
  start_once(true);
  CHECK(step_count == 4);
  CHECK(steps[0] == STEP_RECORD_LOCATED);
  CHECK(steps[1] == STEP_QUEUE_MADE);
  CHECK(steps[2] == STEP_JOB_POSTED);
  CHECK(steps[3] == STEP_QUEUE_STARTED);
  CHECK(posted_job != NULL);
  CHECK(is_scanner_in_queue_config);
  get_microcode_state();
  CHECK(strstr(reply_text, "\"version\":\"3.0.test\"") != NULL);
}

static void test_with_no_stored_image_the_first_open_is_still_posted(void) {
  start_once(false);
  CHECK(step_count == 4);
  CHECK(steps[0] == STEP_RECORD_LOCATED);
  CHECK(steps[2] == STEP_JOB_POSTED);
  CHECK(posted_job != NULL);
  get_microcode_state();
  CHECK(strstr(reply_text, "\"stored\":null") != NULL);
}

int main(void) {
  test_the_first_open_is_posted_after_the_stored_image_is_found();
  test_with_no_stored_image_the_first_open_is_still_posted();
  return TEST_DONE();
}
