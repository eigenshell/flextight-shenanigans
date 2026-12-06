/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sancho.h"
#include "sc_microcode.h"
#include "sc_pico_scanner.h"
#include "sc_queue.h"
#include "sc_scanner.h"
#include "test/ftest.h"

#define STEPS_MAX 8

typedef enum {
  STEP_STORED_IMAGE_LOOKED_UP,
  STEP_SCANNER_MADE,
  STEP_QUEUE_MADE,
  STEP_FIRST_OPEN_POSTED,
  STEP_QUEUE_STARTED
} start_step;

static start_step steps[STEPS_MAX];
static uint32_t step_count;
static const sc_microcode_config* microcode_config_seen;
static bool is_scanner_in_queue_config;
static sc_scanner_config scanner_config;

static void note_step(start_step step) {
  CHECK(step_count < STEPS_MAX);
  steps[step_count++] = step;
}

void sc_microcode_init(const sc_microcode_config* config_outliving_the_run) {
  microcode_config_seen = config_outliving_the_run;
  note_step(STEP_STORED_IMAGE_LOOKED_UP);
}

static const uint8_t* borrow_from_the_microcode_module(
  void* context, char reason[SC_SCANNER_REASON_BYTES]) {
  (void)context;
  (void)reason;
  return NULL;
}

static void give_back_to_the_microcode_module(void* context,
                                              const uint8_t* image) {
  (void)context;
  (void)image;
}

static void note_seen_by_the_microcode_module(void* context,
                                              sc_scanner_seen seen) {
  (void)context;
  (void)seen;
}

static void note_upload_by_the_microcode_module(void* context,
                                                sc_scanner_upload upload,
                                                const char* error_or_null) {
  (void)context;
  (void)upload;
  (void)error_or_null;
}

sc_scanner_image sc_microcode_image(void) {
  sc_scanner_image image = {NULL, borrow_from_the_microcode_module,
                            give_back_to_the_microcode_module};
  return image;
}

sc_scanner_watcher sc_microcode_watcher(void) {
  sc_scanner_watcher watcher = {NULL, note_seen_by_the_microcode_module,
                                note_upload_by_the_microcode_module};
  return watcher;
}

void sc_queue_init(sc_queue* queue, const sc_queue_config* config) {
  memset(queue, 0, sizeof *queue);
  queue->config = *config;
  is_scanner_in_queue_config = config->scanner.scan_window != NULL &&
                               config->scanner.scan_preview != NULL &&
                               config->scanner.park != NULL;
  note_step(STEP_QUEUE_MADE);
}

int32_t sc_queue_start(sc_queue* queue) {
  (void)queue;
  note_step(STEP_QUEUE_STARTED);
  return 0;
}

static sc_window_outcome scan_window(void* context, const sc_window* window,
                                     int64_t keep_lines, uint32_t hold_ms,
                                     const sc_task_context* task,
                                     sc_scan_result* result) {
  (void)context;
  (void)window;
  (void)keep_lines;
  (void)hold_ms;
  (void)task;
  (void)result;
  return SC_WINDOW_FAILED;
}

static sc_window_outcome scan_preview(void* context, int64_t keep_lines,
                                      uint32_t hold_ms,
                                      const sc_task_context* task,
                                      sc_scan_result* result) {
  (void)context;
  (void)keep_lines;
  (void)hold_ms;
  (void)task;
  (void)result;
  return SC_WINDOW_FAILED;
}

static int32_t park(void* context, const sc_message_target* message) {
  (void)context;
  (void)message;
  return 0;
}

void sc_scanner_init(const sc_scanner_config* config_outliving_the_run) {
  scanner_config = *config_outliving_the_run;
  note_step(STEP_SCANNER_MADE);
}

sc_queue_scanner sc_scanner_for_queue(void) {
  sc_queue_scanner scanner;
  memset(&scanner, 0, sizeof scanner);
  scanner.scan_window = scan_window;
  scanner.scan_preview = scan_preview;
  scanner.park = park;
  return scanner;
}

bool sc_scanner_post_first_open(sc_queue* queue) {
  (void)queue;
  note_step(STEP_FIRST_OPEN_POSTED);
  return true;
}

static void start_once(const sc_microcode_config* microcode) {
  static sc_queue queue;
  step_count = 0;
  microcode_config_seen = NULL;
  memset(&scanner_config, 0, sizeof scanner_config);
  sc_message_target message;
  memset(&message, 0, sizeof message);
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  CHECK(sc_pico_scanner_start(microcode, message, &queue, &config) == 0);
}

static void test_the_first_open_is_posted_after_the_stored_image_is_looked_up(
  void) {
  static sc_microcode_config microcode;
  start_once(&microcode);
  CHECK(microcode_config_seen == &microcode);
  CHECK(step_count == 5);
  CHECK(steps[0] == STEP_STORED_IMAGE_LOOKED_UP);
  CHECK(steps[1] == STEP_SCANNER_MADE);
  CHECK(steps[2] == STEP_QUEUE_MADE);
  CHECK(steps[3] == STEP_FIRST_OPEN_POSTED);
  CHECK(steps[4] == STEP_QUEUE_STARTED);
  CHECK(is_scanner_in_queue_config);
}

static void test_the_scanner_borrows_and_tells_through_the_microcode_module(
  void) {
  static sc_microcode_config microcode;
  start_once(&microcode);
  CHECK(scanner_config.image.borrow_or_null ==
        borrow_from_the_microcode_module);
  CHECK(scanner_config.image.give_back == give_back_to_the_microcode_module);
  CHECK(scanner_config.watcher.note_seen == note_seen_by_the_microcode_module);
  CHECK(scanner_config.watcher.note_upload ==
        note_upload_by_the_microcode_module);
}

int main(void) {
  test_the_first_open_is_posted_after_the_stored_image_is_looked_up();
  test_the_scanner_borrows_and_tells_through_the_microcode_module();
  return TEST_DONE();
}
