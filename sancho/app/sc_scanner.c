/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_scanner.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_microcode.h"
#include "ft_upload.h"
#include "io_scsi.h"
#include "sancho.h"
#include "sc_microcode_upload.h"
#include "sc_motion.h"
#include "sc_queue.h"
#include "sc_thread.h"
#include "sc_window.h"

#define MESSAGE_CAPACITY_BYTES 512
#define NO_STORED_IMAGE_REASON \
  "no microcode to upload: none stored (pick MICROCOD.3XX on the page)"
#define NO_SCANNER_ANSWERED_REASON "no scanner answered"
#define NO_MEMORY_FOR_THE_UPLOAD_REASON \
  "no memory for the microcode's upload: try again"
#define UPLOAD_FAILED_REASON "the microcode upload failed"
#define NO_MICROCODE_ANSWER_REASON                           \
  "the microcode did not answer within 30 s of the upload: " \
  "power the scanner off (10 s or more) and on"
#define RESTART_REFUSED_REASON                              \
  "the scanner keeps its microcode: restarting it is only " \
  "known for microcode M333 on loader L302, with the scanner idle"
#define MICROCODE_KEPT_RUNNING_REASON \
  "the scanner kept running its microcode: nothing was uploaded"
#define NO_LOADER_ANSWER_REASON                                  \
  "the scanner did not come back from its restart: switch it "   \
  "off, wait 10 s and switch it on; the next scan then uploads " \
  "the stored microcode"

typedef enum {
  OPEN_ANSWERED,
  OPEN_NOT_ANSWERED,
  OPEN_UPLOAD_REFUSED
} open_outcome;

typedef enum {
  SCANNER_ABSENT,
  SCANNER_IN_ITS_LOADER,
  SCANNER_RUNNING_MICROCODE
} open_scanner_kind;

typedef struct executor_only_state {
  const sc_scanner_config* config;
  io_scanner_handle scanner;
  bool is_lost;
  bool is_cold;
  bool is_quiet;
  bool has_the_last_open_uploaded;
  open_outcome last_open;
  char reason[SC_SCANNER_REASON_BYTES];
} executor_only_state;

static executor_only_state g_executor = {.scanner = IO_NO_SCANNER,
                                         .is_lost = true};

static const sc_message_target* words(void) {
  return g_executor.is_quiet ? NULL : &g_executor.config->message;
}

static void say(const char* format, ...) {
  const sc_message_target* message = &g_executor.config->message;
  if(message->function == NULL || g_executor.is_quiet) return;
  char text[MESSAGE_CAPACITY_BYTES];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  message->function(message->context, SC_MESSAGE_ERROR, text);
}

static void keep_reason(const char* reason) {
  snprintf(g_executor.reason, sizeof g_executor.reason, "%s", reason);
}

static void note_seen(sc_scanner_seen seen) {
  const sc_scanner_watcher* watcher = &g_executor.config->watcher;
  watcher->note_seen(watcher->context, seen);
}

static void note_upload(sc_scanner_upload upload, const char* error_or_null) {
  const sc_scanner_watcher* watcher = &g_executor.config->watcher;
  watcher->note_upload(watcher->context, upload, error_or_null);
}

static void fail_upload(const char* reason) {
  keep_reason(reason);
  note_upload(SC_SCANNER_UPLOAD_FAILED, g_executor.reason);
}

static int32_t upload_microcode(void) {
  say(
    "the scanner is in its loader (after a power-up): uploading "
    "its microcode\n");
  const sc_scanner_image* source = &g_executor.config->image;
  g_executor.reason[0] = '\0';
  note_upload(SC_SCANNER_UPLOAD_RUNNING, NULL);
  const uint8_t* image =
    source->borrow_or_null(source->context, g_executor.reason);
  if(image == NULL) {
    if(g_executor.reason[0] == '\0') keep_reason(NO_STORED_IMAGE_REASON);
    note_upload(SC_SCANNER_UPLOAD_FAILED, g_executor.reason);
    return -1;
  }
  uint8_t* packet = malloc(SC_UPLOAD_PACKET_BYTES);
  if(packet == NULL) {
    source->give_back(source->context, image);
    say("no memory for the microcode's upload\n");
    fail_upload(NO_MEMORY_FOR_THE_UPLOAD_REASON);
    return -1;
  }
  sc_upload_result result = sc_upload_microcode(
    &g_executor.scanner, image, FT_MICROCODE_BYTES, packet, words(), NULL);
  free(packet);
  source->give_back(source->context, image);
  switch(result) {
    case SC_UPLOAD_DONE:
      say("microcode running\n");
      note_upload(SC_SCANNER_UPLOAD_IDLE, NULL);
      return 0;
    case SC_UPLOAD_FAILED:
    case SC_UPLOAD_BAD_IMAGE_NOTHING_SENT:
      say("the microcode upload failed\n");
      fail_upload(UPLOAD_FAILED_REASON);
      return -1;
    case SC_UPLOAD_NO_MICROCODE_ANSWER:
      say(
        "the microcode did not answer within 30 s of the upload. "
        "Power the scanner off (>= 10 s) and on.\n");
      fail_upload(NO_MICROCODE_ANSWER_REASON);
      return -1;
  }
  fail_upload(UPLOAD_FAILED_REASON);
  return -1;
}

static void close_scanner(void) {
  if(g_executor.scanner != IO_NO_SCANNER) io_close_scanner(g_executor.scanner);
  g_executor.scanner = IO_NO_SCANNER;
}

static open_scanner_kind classify_the_open_scanner(void) {
  if(g_executor.scanner == IO_NO_SCANNER) return SCANNER_ABSENT;
  uint8_t inquiry[SC_KEPT_INQUIRY_LENGTH];
  int32_t inquiry_length = sc_copy_kept_inquiry(inquiry);
  if(inquiry_length < 0) return SCANNER_ABSENT;
  if(ft_is_loader(inquiry, (size_t)inquiry_length))
    return SCANNER_IN_ITS_LOADER;
  return SCANNER_RUNNING_MICROCODE;
}

static int32_t lose_the_scanner_none_answered(void) {
  close_scanner();
  say("no scanner answered\n");
  g_executor.is_quiet = false;
  g_executor.last_open = OPEN_NOT_ANSWERED;
  keep_reason(NO_SCANNER_ANSWERED_REASON);
  note_seen(SC_SCANNER_SEEN_NONE);
  return -1;
}

static int32_t upload_to_the_loader_leaving_the_lamp_cold(void) {
  note_seen(SC_SCANNER_SEEN_LOADER);
  g_executor.is_quiet = g_executor.last_open == OPEN_UPLOAD_REFUSED;
  int32_t uploaded = upload_microcode();
  g_executor.is_quiet = false;
  if(uploaded != 0) {
    g_executor.last_open = OPEN_UPLOAD_REFUSED;
    return -1;
  }
  g_executor.is_cold = true;
  g_executor.has_the_last_open_uploaded = true;
  return 0;
}

static int32_t reopen_uploading_to_a_loader(void) {
  close_scanner();
  g_executor.has_the_last_open_uploaded = false;
  g_executor.is_quiet = g_executor.last_open == OPEN_NOT_ANSWERED;
  g_executor.scanner =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, words()).device_handle;
  open_scanner_kind kind = classify_the_open_scanner();
  if(kind == SCANNER_ABSENT) return lose_the_scanner_none_answered();
  g_executor.is_quiet = false;
  if(g_executor.last_open == OPEN_NOT_ANSWERED) {
    say("a scanner answers again\n");
  }
  if(kind == SCANNER_IN_ITS_LOADER &&
     upload_to_the_loader_leaving_the_lamp_cold() != 0)
    return -1;
  note_seen(SC_SCANNER_SEEN_RUNNING);
  g_executor.last_open = OPEN_ANSWERED;
  g_executor.is_lost = false;
  return 0;
}

static bool is_ready(void) {
  if(g_executor.is_lost && reopen_uploading_to_a_loader() != 0) return false;
  return true;
}

static uint32_t take_hold_raised_once_for_a_cold_lamp(uint32_t hold_ms) {
  bool is_cold = g_executor.is_cold;
  g_executor.is_cold = false;
  if(is_cold && hold_ms < SC_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS)
    return SC_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS;
  return hold_ms;
}

static void lose_the_scanner_if_failed_unaborted(sc_window_outcome outcome,
                                                 const sc_task_context* task) {
  bool is_aborted = task->abort_flag_or_null != NULL &&
                    sc_atomic_flag_is_set(task->abort_flag_or_null);
  bool is_failed =
    outcome == SC_WINDOW_FAILED || outcome == SC_WINDOW_BARCODE_PASS_FAILED;
  if(is_failed && is_aborted == false) {
    g_executor.is_lost = true;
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
    g_executor.scanner, window, keep_lines,
    take_hold_raised_once_for_a_cold_lamp(hold_ms), task, result);
  lose_the_scanner_if_failed_unaborted(outcome, task);
  return outcome;
}

static sc_window_outcome read_focus_and_hold(
  void* context, const sc_window* window, int32_t focus_y_um, uint32_t hold_ms,
  const sc_task_context* task, sc_scan_result* result) {
  (void)context;
  if(is_ready() == false) {
    memset(result, 0, sizeof *result);
    return SC_WINDOW_FAILED;
  }
  sc_window_outcome outcome = sc_read_window_focus(
    g_executor.scanner, window, focus_y_um,
    take_hold_raised_once_for_a_cold_lamp(hold_ms), task, result);
  lose_the_scanner_if_failed_unaborted(outcome, task);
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
  sc_window_outcome outcome = sc_scan_preview(
    g_executor.scanner, keep_lines,
    take_hold_raised_once_for_a_cold_lamp(hold_ms), task, result);
  lose_the_scanner_if_failed_unaborted(outcome, task);
  return outcome;
}

static int32_t park(void* context, const sc_message_target* message) {
  (void)context;
  if(is_ready() == false) return -1;
  sc_run_end_held_window(g_executor.scanner, message);
  int32_t answer = sc_park(g_executor.scanner, message);
  if(answer != 0) g_executor.is_lost = true;
  return answer;
}

void sc_scanner_init(const sc_scanner_config* config_outliving_the_run) {
  memset(&g_executor, 0, sizeof g_executor);
  g_executor.config = config_outliving_the_run;
  g_executor.scanner = IO_NO_SCANNER;
  g_executor.is_lost = true;
  g_executor.last_open = OPEN_ANSWERED;
}

sc_queue_scanner sc_scanner_for_queue(void) {
  sc_queue_scanner scanner;
  memset(&scanner, 0, sizeof scanner);
  scanner.scan_window = scan_window;
  scanner.scan_preview = scan_preview;
  scanner.read_focus_and_hold = read_focus_and_hold;
  scanner.park = park;
  return scanner;
}

static void open_the_scanner_first(void* context) {
  (void)context;
  if(reopen_uploading_to_a_loader() != 0) {
    say("no scanner yet; each task tries again\n");
  }
}

bool sc_scanner_post_first_open(sc_queue* queue) {
  return sc_queue_post_call(queue, open_the_scanner_first, NULL);
}

static void forget_the_last_open_so_this_one_is_said(void) {
  g_executor.last_open = OPEN_ANSWERED;
}

int32_t sc_scanner_bring_up(char reason[SC_SCANNER_REASON_BYTES]) {
  if(g_executor.is_lost == false) return 0;
  forget_the_last_open_so_this_one_is_said();
  if(reopen_uploading_to_a_loader() == 0) return 0;
  snprintf(reason, SC_SCANNER_REASON_BYTES, "%s", g_executor.reason);
  return -1;
}

static int32_t check_an_image_is_stored_before_the_scanner_needs_it(
  char reason[SC_SCANNER_REASON_BYTES]) {
  const sc_scanner_image* source = &g_executor.config->image;
  reason[0] = '\0';
  const uint8_t* image = source->borrow_or_null(source->context, reason);
  if(image != NULL) {
    source->give_back(source->context, image);
    return 0;
  }
  if(reason[0] == '\0')
    snprintf(reason, SC_SCANNER_REASON_BYTES, "%s", NO_STORED_IMAGE_REASON);
  return -1;
}

static int32_t restart_then_upload(char reason[SC_SCANNER_REASON_BYTES]) {
  switch(sc_restart_into_the_loader(g_executor.scanner,
                                    &g_executor.config->message)) {
    case SC_RESTART_LOADER_ANSWERS:
      g_executor.is_lost = true;
      return sc_scanner_bring_up(reason);
    case SC_RESTART_REFUSED_AND_NOTHING_CHANGED:
      snprintf(reason, SC_SCANNER_REASON_BYTES, "%s", RESTART_REFUSED_REASON);
      return -1;
    case SC_RESTART_MICROCODE_KEPT_RUNNING:
      snprintf(reason, SC_SCANNER_REASON_BYTES, "%s",
               MICROCODE_KEPT_RUNNING_REASON);
      return -1;
    case SC_RESTART_NO_ANSWER:
      break;
  }
  g_executor.is_lost = true;
  lose_the_scanner_none_answered();
  snprintf(reason, SC_SCANNER_REASON_BYTES, "%s", NO_LOADER_ANSWER_REASON);
  return -1;
}

int32_t sc_scanner_send_the_stored_microcode(
  char reason[SC_SCANNER_REASON_BYTES]) {
  if(check_an_image_is_stored_before_the_scanner_needs_it(reason) != 0)
    return -1;
  if(g_executor.is_lost) {
    if(sc_scanner_bring_up(reason) != 0) return -1;
    if(g_executor.has_the_last_open_uploaded) return 0;
  }
  return restart_then_upload(reason);
}

void sc_scanner_close(void) {
  close_scanner();
  g_executor.is_lost = true;
}
