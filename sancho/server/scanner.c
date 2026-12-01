/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "scanner.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_upload.h"
#include "io_host.h"
#include "io_scsi.h"
#include "microcode.h"
#include "sc_firmware.h"
#include "sc_motion.h"
#include "sc_window.h"

#define MICROCODE_BYTES (FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT)
#define MESSAGE_CAPACITY_BYTES (IO_PATH_MAX + 512)

static pthread_mutex_t g_scanner_lock = PTHREAD_MUTEX_INITIALIZER;
static scanner_config g_config;
static bool g_must_reopen_before_next = true;
static bool g_is_lamp_cold_after_upload;
static uint32_t g_first_hold_ms = SCANNER_WARM_LAMP_FIRST_HOLD_MS;

typedef enum {
  MICROCODE_ANSWERED_OR_NO_REOPEN_YET,
  NO_SCANNER_ANSWERED,
  LOADER_UPLOAD_FAILED
} reopen_outcome;

static reopen_outcome g_last_reopen = MICROCODE_ANSWERED_OR_NO_REOPEN_YET;
static bool g_is_repeat_of_last_failure;
static char g_last_open_failure_reason[MICROCODE_ERROR_CAPACITY_BYTES];

void scanner_init(const scanner_config* config_outliving_the_run) {
  g_config = *config_outliving_the_run;
}

static const sc_message_target* message_unless_repeat(void) {
  return g_is_repeat_of_last_failure ? NULL : &g_config.message;
}

static void say(sc_message_stream stream, const char* format, ...) {
  sc_message_function* function = g_config.message.function;
  if(function == NULL || g_is_repeat_of_last_failure) return;
  char text[MESSAGE_CAPACITY_BYTES];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  function(g_config.message.context, stream, text);
}

static int32_t find_first_openable_microcode_path(
  char path[FT_UPLOAD_PATH_BYTES]) {
  static char candidates[2][FT_UPLOAD_PATH_BYTES];
  char exe[IO_PATH_MAX + 1];
  io_own_exe_path(exe);
  uint32_t count =
    ft_find_microcode_paths(g_config.microcode_path_or_null, exe, candidates);
  for(uint32_t index = 0; index < count; index++) {
    FILE* file = fopen(candidates[index], "rb");
    if(file == NULL) continue;
    fclose(file);
    memcpy(path, candidates[index], FT_UPLOAD_PATH_BYTES);
    return 0;
  }
  say(SC_MESSAGE_ERROR, "ftwebd: no microcode file. Tried:\n");
  for(uint32_t index = 0; index < count; index++) {
    say(SC_MESSAGE_ERROR, "  %s\n", candidates[index]);
  }
  say(SC_MESSAGE_ERROR,
      "Pick %s on the page, put it beside ftwebd or give --microcode PATH.\n",
      FT_MICROCODE_FILE);
  return -1;
}

static void keep_open_failure_reason(const char* reason) {
  snprintf(g_last_open_failure_reason, sizeof g_last_open_failure_reason, "%s",
           reason);
}

static void fail_upload(const char* reason) {
  keep_open_failure_reason(reason);
  microcode_note_upload(MICROCODE_FAILED, reason);
}

static int32_t read_microcode_file_checking_size_only(
  uint8_t image[MICROCODE_BYTES]) {
  char path[FT_UPLOAD_PATH_BYTES];
  if(find_first_openable_microcode_path(path) != 0) return -1;
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    say(SC_MESSAGE_ERROR, "%s: %s\n", path, strerror(errno));
    return -1;
  }
  size_t length = fread(image, 1, MICROCODE_BYTES, file);
  int byte_past_the_image = fgetc(file);
  fclose(file);
  if(length != MICROCODE_BYTES || byte_past_the_image != EOF) {
    say(SC_MESSAGE_ERROR, "%s is not %d bytes (MICROCOD.3XX)\n", path,
        MICROCODE_BYTES);
    return -1;
  }
  say(SC_MESSAGE_ERROR, "ftwebd: microcode %s\n", path);
  return 0;
}

static int32_t upload_stored_image_else_file(void) {
  say(SC_MESSAGE_ERROR,
      "ftwebd: the scanner is in its loader (after a power-up): uploading "
      "its microcode\n");
  uint8_t* image = malloc(MICROCODE_BYTES);
  if(image == NULL) {
    keep_open_failure_reason("no microcode to upload: out of memory");
    return -1;
  }
  if(microcode_copy_stored(image)) {
    say(SC_MESSAGE_ERROR, "ftwebd: microcode: the stored image\n");
  } else if(read_microcode_file_checking_size_only(image) != 0) {
    free(image);
    keep_open_failure_reason(
      "no microcode to upload: none stored, no MICROCOD.3XX file");
    return -1;
  }
  microcode_note_upload(MICROCODE_UPLOADING, NULL);
  sc_upload_result result =
    sc_upload_microcode(image, MICROCODE_BYTES, message_unless_repeat(), NULL);
  free(image);
  switch(result) {
    case SC_UPLOAD_DONE:
      say(SC_MESSAGE_ERROR, "ftwebd: microcode running\n");
      microcode_note_upload(MICROCODE_IDLE, NULL);
      return 0;
    case SC_UPLOAD_FAILED:
    case SC_UPLOAD_BAD_IMAGE_NOTHING_SENT:
      say(SC_MESSAGE_ERROR, "ftwebd: the microcode upload failed\n");
      fail_upload("the microcode upload failed");
      return -1;
    case SC_UPLOAD_NO_MICROCODE_ANSWER:
      say(SC_MESSAGE_ERROR,
          "ftwebd: the microcode did not answer within 30 s of the upload. "
          "Power the scanner off (>= 10 s) and on.\n");
      fail_upload(
        "the microcode did not answer within 30 s of the upload: "
        "power the scanner off (10 s or more) and on");
      return -1;
  }
  fail_upload("the microcode upload failed");
  return -1;
}

/* Closes the open scanner. The transport's handle (g_io_open_scanner_or_none)
 * is the one open scanner: an upload closes the loader's and may open the
 * microcode on another device (sc_firmware.c), so no copy of it is kept
 * here, and it is closed once, as ft's main does. */
static void close_scanner(void) {
  if(g_io_open_scanner_or_none != IO_NO_SCANNER)
    io_close_scanner(g_io_open_scanner_or_none);
  g_io_open_scanner_or_none = IO_NO_SCANNER;
}

static int32_t reopen(void) {
  close_scanner();
  g_is_repeat_of_last_failure = g_last_reopen == NO_SCANNER_ANSWERED;
  scanner_info info = sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL,
                                               message_unless_repeat());
  if(info.device_handle == IO_NO_SCANNER) {
    say(SC_MESSAGE_ERROR, "ftwebd: no scanner answered\n");
    g_is_repeat_of_last_failure = false;
    g_last_reopen = NO_SCANNER_ANSWERED;
    keep_open_failure_reason("no scanner answered");
    microcode_note_scanner(MICROCODE_SCANNER_NONE);
    return -1;
  }
  g_is_repeat_of_last_failure = false;
  if(g_last_reopen == NO_SCANNER_ANSWERED) {
    say(SC_MESSAGE_ERROR, "ftwebd: a scanner answers again\n");
  }
  uint8_t inquiry[SC_KEPT_INQUIRY_LENGTH];
  int32_t inquiry_length = sc_copy_kept_inquiry(inquiry);
  if(inquiry_length < 0) return -1;
  if(ft_is_loader(inquiry, (size_t)inquiry_length)) {
    microcode_note_scanner(MICROCODE_SCANNER_LOADER);
    g_is_repeat_of_last_failure = g_last_reopen == LOADER_UPLOAD_FAILED;
    int32_t uploaded = upload_stored_image_else_file();
    g_is_repeat_of_last_failure = false;
    if(uploaded != 0) {
      g_last_reopen = LOADER_UPLOAD_FAILED;
      return -1;
    }
    g_is_lamp_cold_after_upload = true;
  }
  microcode_note_scanner(MICROCODE_SCANNER_RUNNING);
  g_last_reopen = MICROCODE_ANSWERED_OR_NO_REOPEN_YET;
  g_must_reopen_before_next = false;
  return 0;
}

int32_t scanner_open(void) {
  pthread_mutex_lock(&g_scanner_lock);
  int32_t answer = reopen();
  if(answer == 0 && g_is_lamp_cold_after_upload) {
    g_first_hold_ms = SCANNER_COLD_LAMP_HOLD_MS;
  }
  g_is_lamp_cold_after_upload = false;
  pthread_mutex_unlock(&g_scanner_lock);
  return answer;
}

uint32_t scanner_first_hold_ms(void) { return g_first_hold_ms; }

static void forget_last_failure_so_this_open_is_said(void) {
  g_last_reopen = MICROCODE_ANSWERED_OR_NO_REOPEN_YET;
}

int32_t scanner_bring_up(char reason[MICROCODE_ERROR_CAPACITY_BYTES]) {
  pthread_mutex_lock(&g_scanner_lock);
  int32_t answer = 0;
  if(g_must_reopen_before_next) {
    forget_last_failure_so_this_open_is_said();
    answer = reopen();
  }
  if(answer != 0) {
    snprintf(reason, MICROCODE_ERROR_CAPACITY_BYTES, "%s",
             g_last_open_failure_reason);
  }
  pthread_mutex_unlock(&g_scanner_lock);
  return answer;
}

static bool reopen_if_lost_and_say_if_ready(void) {
  if(g_must_reopen_before_next && reopen() != 0) return false;
  return true;
}

static uint32_t hold_ms_raised_for_a_cold_lamp(uint32_t hold_ms) {
  bool is_cold = g_is_lamp_cold_after_upload;
  g_is_lamp_cold_after_upload = false;
  if(is_cold && hold_ms < SCANNER_COLD_LAMP_HOLD_MS) {
    return SCANNER_COLD_LAMP_HOLD_MS;
  }
  return hold_ms;
}

static void lose_scanner_if_failed_unaborted(sc_window_outcome outcome,
                                             const sc_task_context* task) {
  bool is_aborted = task->abort_flag_or_null != NULL &&
                    sc_atomic_flag_is_set(task->abort_flag_or_null);
  if(outcome == SC_WINDOW_FAILED && is_aborted == false) {
    g_must_reopen_before_next = true;
  }
}

static sc_window_outcome scan_window(void* context, const sc_window* window,
                                     int64_t keep_lines, uint32_t hold_ms,
                                     const sc_task_context* task,
                                     sc_scan_result* result) {
  (void)context;
  pthread_mutex_lock(&g_scanner_lock);
  sc_window_outcome outcome = SC_WINDOW_FAILED;
  if(reopen_if_lost_and_say_if_ready()) {
    outcome =
      sc_scan_window(window, keep_lines,
                     hold_ms_raised_for_a_cold_lamp(hold_ms), task, result);
    lose_scanner_if_failed_unaborted(outcome, task);
  } else {
    memset(result, 0, sizeof *result);
  }
  pthread_mutex_unlock(&g_scanner_lock);
  return outcome;
}

static sc_window_outcome scan_preview(void* context, int64_t keep_lines,
                                      uint32_t hold_ms,
                                      const sc_task_context* task,
                                      sc_scan_result* result) {
  (void)context;
  pthread_mutex_lock(&g_scanner_lock);
  sc_window_outcome outcome = SC_WINDOW_FAILED;
  if(reopen_if_lost_and_say_if_ready()) {
    outcome = sc_scan_preview(
      keep_lines, hold_ms_raised_for_a_cold_lamp(hold_ms), task, result);
    lose_scanner_if_failed_unaborted(outcome, task);
  } else {
    memset(result, 0, sizeof *result);
  }
  pthread_mutex_unlock(&g_scanner_lock);
  return outcome;
}

static int32_t park(void* context, const sc_message_target* message) {
  (void)context;
  pthread_mutex_lock(&g_scanner_lock);
  int32_t answer = -1;
  if(reopen_if_lost_and_say_if_ready()) {
    answer = sc_park(message);
    if(answer != 0) g_must_reopen_before_next = true;
  }
  pthread_mutex_unlock(&g_scanner_lock);
  return answer;
}

sc_queue_scanner scanner_for_queue(void) {
  sc_queue_scanner scanner;
  memset(&scanner, 0, sizeof scanner);
  scanner.scan_window_or_null = scan_window;
  scanner.scan_preview_or_null = scan_preview;
  scanner.park_or_null = park;
  return scanner;
}

void scanner_close(void) {
  pthread_mutex_lock(&g_scanner_lock);
  close_scanner();
  g_must_reopen_before_next = true;
  pthread_mutex_unlock(&g_scanner_lock);
}
