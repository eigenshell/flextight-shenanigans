/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_upload.h"
#include "io_scsi.h"
#include "sc_holder_code.h"
#include "sc_holders.h"
#include "sc_queue.h"
#include "sc_scanner.h"
#include "sc_thread.h"
#include "sc_window.h"
#include "test/ftest.h"

#define WATCHER_CALLS_MAX 16
#define SAID_TEXT_BYTES 4096
#define HANDLE_LOG_LINE_BYTES 64
#define SCAN_LAMP 255
#define NO_STORED_IMAGE_REASON \
  "no microcode to upload: none stored (pick MICROCOD.3XX on the page)"
#define REASON_THE_IMAGE_GIVES "no microcode to upload: the store is unreadable"

typedef enum { CALL_SEEN, CALL_UPLOAD } watcher_call_kind;

typedef struct watcher_call {
  watcher_call_kind kind;
  sc_scanner_seen seen;
  sc_scanner_upload upload;
  char error[SC_SCANNER_REASON_BYTES];
} watcher_call;

static watcher_call g_calls[WATCHER_CALLS_MAX];
static uint32_t g_call_count;
static char g_said[SAID_TEXT_BYTES];
static uint8_t g_image[FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT];
static bool g_is_image_stored;
static bool g_does_the_image_say_why_it_has_none;
static int32_t g_images_lent;
static bool g_was_sending_noted_before_the_borrow;
static sc_atomic_flag g_abort;
static sc_scan_sinks g_sinks;
static sc_holder_code_filter g_preview_memory;

static const uint8_t* borrow_image_or_null(
  void* context, char reason[SC_SCANNER_REASON_BYTES]);

static bool is_upload_call(uint32_t index, sc_scanner_upload upload);

static const uint8_t* borrow_image_or_null(
  void* context, char reason[SC_SCANNER_REASON_BYTES]) {
  (void)context;
  g_was_sending_noted_before_the_borrow =
    g_call_count > 0 &&
    is_upload_call(g_call_count - 1, SC_SCANNER_UPLOAD_RUNNING);
  if(g_is_image_stored == false) {
    if(g_does_the_image_say_why_it_has_none)
      snprintf(reason, SC_SCANNER_REASON_BYTES, "%s", REASON_THE_IMAGE_GIVES);
    return NULL;
  }
  g_images_lent++;
  return g_image;
}

static void give_back_image(void* context, const uint8_t* image) {
  (void)context;
  CHECK(image == g_image);
  g_images_lent--;
}

static void note_call(watcher_call call) {
  CHECK(g_call_count < WATCHER_CALLS_MAX);
  g_calls[g_call_count++] = call;
}

static void note_seen(void* context, sc_scanner_seen seen) {
  (void)context;
  watcher_call call;
  memset(&call, 0, sizeof call);
  call.kind = CALL_SEEN;
  call.seen = seen;
  note_call(call);
}

static void note_upload(void* context, sc_scanner_upload upload,
                        const char* error_or_null) {
  (void)context;
  watcher_call call;
  memset(&call, 0, sizeof call);
  call.kind = CALL_UPLOAD;
  call.upload = upload;
  if(error_or_null != NULL)
    snprintf(call.error, sizeof call.error, "%s", error_or_null);
  note_call(call);
}

static void keep_said(void* context, sc_message_stream stream,
                      const char* text) {
  (void)context;
  (void)stream;
  size_t length = strlen(g_said);
  snprintf(g_said + length, sizeof g_said - length, "%s", text);
}

static bool is_seen_call(uint32_t index, sc_scanner_seen seen) {
  return index < g_call_count &&
         g_calls[index].kind == CALL_SEEN &&
         g_calls[index].seen == seen;
}

static bool is_upload_call(uint32_t index, sc_scanner_upload upload) {
  return index < g_call_count &&
         g_calls[index].kind == CALL_UPLOAD &&
         g_calls[index].upload == upload;
}

static const watcher_call* find_last_call(watcher_call_kind kind) {
  for(uint32_t index = g_call_count; index > 0; index--) {
    if(g_calls[index - 1].kind == kind) return &g_calls[index - 1];
  }
  return NULL;
}

static const char* get_handle_log_path(void) {
  const char* path = getenv("FTIO_FAKE_HANDLE_LOG");
  CHECK(path != NULL && path[0] != '\0');
  return path;
}

static uint32_t count_opens(void) {
  FILE* file = fopen(get_handle_log_path(), "r");
  if(file == NULL) return 0;
  uint32_t opens = 0;
  char line[HANDLE_LOG_LINE_BYTES];
  while(fgets(line, sizeof line, file) != NULL) {
    if(strncmp(line, "open ", 5) == 0) opens++;
  }
  fclose(file);
  return opens;
}

static void use_scanners(const char* devs) {
  CHECK(setenv("FTIO_FAKE_DEVS", devs, 1) == 0);
}

static void start_scanner(const char* devs, bool is_image_stored) {
  static sc_scanner_config config;
  sc_scanner_close();
  use_scanners(devs);
  remove(get_handle_log_path());
  g_is_image_stored = is_image_stored;
  g_does_the_image_say_why_it_has_none = false;
  g_images_lent = 0;
  g_call_count = 0;
  g_said[0] = '\0';
  memset(&config, 0, sizeof config);
  config.message.function = keep_said;
  config.image.borrow_or_null = borrow_image_or_null;
  config.image.give_back = give_back_image;
  config.watcher.note_seen = note_seen;
  config.watcher.note_upload = note_upload;
  sc_scanner_init(&config);
}

static sc_window_outcome preview(bool is_aborted_before_it_fails) {
  if(is_aborted_before_it_fails) {
    sc_atomic_flag_set(&g_abort);
  } else {
    sc_atomic_flag_clear(&g_abort);
  }
  memset(&g_sinks, 0, sizeof g_sinks);
  g_sinks.preview_memory_or_null = &g_preview_memory;
  sc_task_context task;
  memset(&task, 0, sizeof task);
  task.abort_flag_or_null = &g_abort;
  task.lamp_level_or_keep = SCAN_LAMP;
  task.first_hold_ms = SC_SCANNER_WARM_LAMP_FIRST_HOLD_MS;
  task.lens = &ft_lens_default;
  task.sinks = &g_sinks;
  task.holder_id = "24x217";
  sc_scan_result result;
  sc_queue_scanner scanner = sc_scanner_for_queue();
  return scanner.scan_preview(scanner.context, SC_WINDOW_ALL_LINES,
                              SC_QUEUE_SCAN_HOLD_MS, &task, &result);
}

static void test_upload_then_only_the_next_scan_holds_cold(void) {
  start_scanner("loader-up-scan", true);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_bring_up(reason) == 0);
  CHECK(g_call_count == 4);
  CHECK(is_seen_call(0, SC_SCANNER_SEEN_LOADER));
  CHECK(is_upload_call(1, SC_SCANNER_UPLOAD_RUNNING));
  CHECK(g_was_sending_noted_before_the_borrow);
  CHECK(is_upload_call(2, SC_SCANNER_UPLOAD_IDLE));
  CHECK(is_seen_call(3, SC_SCANNER_SEEN_RUNNING));
  CHECK(g_images_lent == 0);
  uint32_t first_scan_start_ms = io_monotonic_ms();
  CHECK(preview(false) == SC_WINDOW_SCANNED);
  CHECK(io_monotonic_ms() - first_scan_start_ms >=
        SC_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS);
  uint32_t second_scan_start_ms = io_monotonic_ms();
  CHECK(preview(false) == SC_WINDOW_SCANNED);
  CHECK(io_monotonic_ms() - second_scan_start_ms <
        SC_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS);
  sc_scanner_close();
}

static void test_no_stored_image_fails_and_tells(void) {
  start_scanner("loader", false);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_bring_up(reason) == -1);
  CHECK(strcmp(reason, NO_STORED_IMAGE_REASON) == 0);
  const watcher_call* upload = find_last_call(CALL_UPLOAD);
  CHECK(upload != NULL);
  CHECK(upload->upload == SC_SCANNER_UPLOAD_FAILED);
  CHECK(strcmp(upload->error, NO_STORED_IMAGE_REASON) == 0);
  CHECK(g_was_sending_noted_before_the_borrow);
  const watcher_call* seen = find_last_call(CALL_SEEN);
  CHECK(seen != NULL && seen->seen == SC_SCANNER_SEEN_LOADER);
  sc_scanner_close();
}

static void test_the_reason_the_image_gives_is_told(void) {
  start_scanner("loader", false);
  g_does_the_image_say_why_it_has_none = true;
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_bring_up(reason) == -1);
  CHECK(strcmp(reason, REASON_THE_IMAGE_GIVES) == 0);
  const watcher_call* upload = find_last_call(CALL_UPLOAD);
  CHECK(upload != NULL && upload->upload == SC_SCANNER_UPLOAD_FAILED);
  CHECK(strcmp(upload->error, REASON_THE_IMAGE_GIVES) == 0);
  sc_scanner_close();
}

static void test_no_scanner(void) {
  start_scanner("none", true);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_bring_up(reason) == -1);
  CHECK(strcmp(reason, "no scanner answered") == 0);
  const watcher_call* seen = find_last_call(CALL_SEEN);
  CHECK(seen != NULL && seen->seen == SC_SCANNER_SEEN_NONE);
  CHECK(strstr(g_said, "no scanner answered\n") != NULL);
  sc_scanner_close();
}

static void test_the_first_open_is_a_job_that_says_each_task_tries_again(void) {
  static sc_queue queue;
  start_scanner("none", true);
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.first_hold_ms = SC_SCANNER_WARM_LAMP_FIRST_HOLD_MS;
  config.scanner = sc_scanner_for_queue();
  sc_queue_init(&queue, &config);
  CHECK(sc_scanner_post_first_open(&queue));
  CHECK(g_call_count == 0);
  CHECK(sc_queue_step(&queue) == SC_STEP_QUEUED_CALL);
  const watcher_call* seen = find_last_call(CALL_SEEN);
  CHECK(seen != NULL && seen->seen == SC_SCANNER_SEEN_NONE);
  CHECK(strstr(g_said, "no scanner yet; each task tries again\n") != NULL);
  CHECK(strstr(g_said, "ftwebd") == NULL);
  sc_queue_destroy(&queue);
  sc_scanner_close();
}

static void test_unaborted_failure_loses_the_scanner_then_reopens(void) {
  start_scanner("micro-scan", true);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_bring_up(reason) == 0);
  CHECK(count_opens() == 1);
  use_scanners("gone");
  CHECK(preview(false) == SC_WINDOW_FAILED);
  use_scanners("micro-scan");
  CHECK(preview(false) == SC_WINDOW_SCANNED);
  CHECK(count_opens() == 2);
  sc_scanner_close();
}

static void test_aborted_failure_keeps_the_scanner(void) {
  start_scanner("micro-scan", true);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_bring_up(reason) == 0);
  CHECK(count_opens() == 1);
  use_scanners("gone");
  CHECK(preview(true) == SC_WINDOW_FAILED);
  use_scanners("micro-scan");
  CHECK(preview(false) == SC_WINDOW_SCANNED);
  CHECK(count_opens() == 1);
  sc_scanner_close();
}

static void use_restart(const char* outcome) {
  CHECK(setenv("FTIO_FAKE_RESTART", outcome, 1) == 0);
}

static void bring_up_running_microcode(bool is_image_stored) {
  use_restart("");
  start_scanner("micro-scan", is_image_stored);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_bring_up(reason) == 0);
  g_call_count = 0;
}

static void test_the_stored_microcode_is_sent_without_a_power_cycle(void) {
  bring_up_running_microcode(true);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_send_the_stored_microcode(reason) == 0);
  CHECK(reason[0] == '\0');
  CHECK(g_call_count == 4);
  CHECK(is_seen_call(0, SC_SCANNER_SEEN_LOADER));
  CHECK(is_upload_call(1, SC_SCANNER_UPLOAD_RUNNING));
  CHECK(is_upload_call(2, SC_SCANNER_UPLOAD_IDLE));
  CHECK(is_seen_call(3, SC_SCANNER_SEEN_RUNNING));
  CHECK(g_images_lent == 0);
  CHECK(preview(false) == SC_WINDOW_SCANNED);
  sc_scanner_close();
}

static void test_a_restart_without_an_answer_asks_for_the_power_switch(void) {
  bring_up_running_microcode(true);
  use_restart("no-answer");
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_send_the_stored_microcode(reason) == -1);
  CHECK(strstr(reason, "switch it off, wait 10 s and switch it on") != NULL);
  CHECK(g_call_count == 1);
  CHECK(is_seen_call(0, SC_SCANNER_SEEN_NONE));
  use_restart("");
  CHECK(preview(false) == SC_WINDOW_SCANNED);
  CHECK(find_last_call(CALL_SEEN)->seen == SC_SCANNER_SEEN_RUNNING);
  CHECK(find_last_call(CALL_UPLOAD)->upload == SC_SCANNER_UPLOAD_IDLE);
  sc_scanner_close();
}

static void check_the_scanner_keeps_its_microcode(const char* restart,
                                                  bool is_image_stored,
                                                  const char* expected) {
  bring_up_running_microcode(is_image_stored);
  use_restart(restart);
  char reason[SC_SCANNER_REASON_BYTES] = "";
  CHECK(sc_scanner_send_the_stored_microcode(reason) == -1);
  CHECK(strstr(reason, expected) != NULL);
  CHECK(g_call_count == 0);
  CHECK(preview(false) == SC_WINDOW_SCANNED);
  CHECK(count_opens() == 1);
  sc_scanner_close();
  use_restart("");
}

static void test_the_scanner_keeps_its_microcode_when_it_cannot_restart(void) {
  check_the_scanner_keeps_its_microcode("another-loader", true,
                                        "keeps its microcode");
  check_the_scanner_keeps_its_microcode("ignored", true,
                                        "kept running its microcode");
  check_the_scanner_keeps_its_microcode("", false, NO_STORED_IMAGE_REASON);
}

int main(void) {
  CHECK(ft_load_holders(sc_embedded_holder_files,
                        sc_embedded_holder_file_count) == 0);
  test_upload_then_only_the_next_scan_holds_cold();
  test_no_stored_image_fails_and_tells();
  test_the_reason_the_image_gives_is_told();
  test_no_scanner();
  test_the_first_open_is_a_job_that_says_each_task_tries_again();
  test_unaborted_failure_loses_the_scanner_then_reopens();
  test_aborted_failure_keeps_the_scanner();
  test_the_stored_microcode_is_sent_without_a_power_cycle();
  test_a_restart_without_an_answer_asks_for_the_power_switch();
  test_the_scanner_keeps_its_microcode_when_it_cannot_restart();
  return TEST_DONE();
}
