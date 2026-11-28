/* SPDX-License-Identifier: GPL-2.0-or-later */
/* scanner.h. The microcode file's search and read are ft/microcode.c's
 * (find_microcode, read_microcode, upload_microcode, cli_auto_upload),
 * their messages through the message function; the stored image comes
 * first (microcode.h). */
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

/* the whole MICROCOD.3XX: 16 chunks of 4096 bytes */
#define MICROCODE_BYTES (FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT)
/* a message's text at its longest */
#define MESSAGE_MAX (IO_PATH_MAX + 512)

/* every public function below holds it: the executor's scans and
 * parks, a POST's upload (scanner_bring_up), the start and the stop */
static pthread_mutex_t g_scanner_lock = PTHREAD_MUTEX_INITIALIZER;
static scanner_config g_config;
/* no scanner is open, or the last scan or park failed: open it again
 * before the next */
static bool g_is_lost = true;
/* the microcode was uploaded since the last scan: hold the cold lamp's
 * time before the next */
static bool g_is_cold;
/* scanner_first_hold_ms's answer */
static uint32_t g_first_hold_ms = SCANNER_FIRST_HOLD_MS;

/* How the last reopen ended. A retry (every scan, every park retry)
 * that fails the same way again says nothing: only the changes are
 * said. */
typedef enum {
  /* the microcode answered (or no reopen yet) */
  OPENED,
  /* no scanner answered */
  NOT_ANSWERED,
  /* a loader answered; its microcode upload failed */
  UPLOAD_FAILED
} open_state;

static open_state g_last_open = OPENED;
/* this retry says nothing (it failed the same way before) */
static bool g_is_quiet;
/* why the last open failed, in a few words (scanner_bring_up's reason) */
static char g_reason[MICROCODE_ERROR_MAX];

void scanner_init(const scanner_config* config) { g_config = *config; }

/* What Sancho's calls may say now: nothing while quiet. */
static sc_message_function* words(void) {
  return g_is_quiet ? NULL : g_config.message;
}

static void say(sc_message_stream stream, const char* format, ...) {
  if(g_config.message == NULL || g_is_quiet) return;
  char text[MESSAGE_MAX];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  g_config.message(stream, text);
}

/* The MICROCOD.3XX to upload into path: the first candidate that opens
 * (ft_find_microcode_paths). 0, or -1 with the paths tried said. */
static int32_t find_microcode(char path[FT_UPLOAD_PATH_BYTES]) {
  static char candidates[2][FT_UPLOAD_PATH_BYTES];
  char exe[IO_PATH_MAX + 1];
  io_own_exe_path(exe);
  uint32_t count = ft_find_microcode_paths(g_config.microcode, exe, candidates);
  for(uint32_t index = 0; index < count; index++) {
    FILE* file = fopen(candidates[index], "rb");
    if(file == NULL) continue;
    fclose(file);
    /* a candidate is NUL-terminated within FT_UPLOAD_PATH_BYTES */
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

/* Keeps reason as why the open failed. */
static void keep_reason(const char* reason) {
  snprintf(g_reason, sizeof g_reason, "%s", reason);
}

/* An upload of an image failed: why, kept and noted (microcode.h). */
static void fail_upload(const char* reason) {
  keep_reason(reason);
  microcode_note_upload(MICROCODE_FAILED, reason);
}

/* The MICROCOD.3XX file (--microcode, else beside ftwebd, else the
 * current directory) into image, checked for its size only, as ft
 * does. 0, or -1 (said why). */
static int32_t read_microcode_file(uint8_t image[MICROCODE_BYTES]) {
  char path[FT_UPLOAD_PATH_BYTES];
  if(find_microcode(path) != 0) return -1;
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    say(SC_MESSAGE_ERROR, "%s: %s\n", path, strerror(errno));
    return -1;
  }
  size_t length = fread(image, 1, MICROCODE_BYTES, file);
  /* one byte more than the image: a longer file is not the microcode */
  int extra = fgetc(file);
  fclose(file);
  if(length != MICROCODE_BYTES || extra != EOF) {
    say(SC_MESSAGE_ERROR, "%s is not %d bytes (MICROCOD.3XX)\n", path,
        MICROCODE_BYTES);
    return -1;
  }
  say(SC_MESSAGE_ERROR, "ftwebd: microcode %s\n", path);
  return 0;
}

/* The loader gets the microcode: the stored image (microcode.h), else
 * the file. 0, or -1 (said why, the reason kept). */
static int32_t upload_microcode(void) {
  say(SC_MESSAGE_ERROR,
      "ftwebd: the scanner is in its loader (after a power-up): uploading "
      "its microcode\n");
  /* on the heap while it goes up, never kept (the Pico port, Part A) */
  uint8_t* image = malloc(MICROCODE_BYTES);
  if(image == NULL) {
    keep_reason("no microcode to upload: out of memory");
    return -1;
  }
  if(microcode_copy_stored(image)) {
    say(SC_MESSAGE_ERROR, "ftwebd: microcode: the stored image\n");
  } else if(read_microcode_file(image) != 0) {
    free(image);
    keep_reason("no microcode to upload: none stored, no MICROCOD.3XX file");
    return -1;
  }
  microcode_note_upload(MICROCODE_UPLOADING, NULL);
  sc_upload_result result =
    sc_upload_microcode(image, MICROCODE_BYTES, words(), NULL);
  free(image);
  switch(result) {
    case SC_UPLOAD_DONE:
      say(SC_MESSAGE_ERROR, "ftwebd: microcode running\n");
      microcode_note_upload(MICROCODE_IDLE, NULL);
      return 0;
    case SC_UPLOAD_FAILED:
    case SC_UPLOAD_BAD_IMAGE:
      say(SC_MESSAGE_ERROR, "ftwebd: the microcode upload failed\n");
      fail_upload("the microcode upload failed");
      return -1;
    case SC_UPLOAD_NO_ANSWER:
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

/* Closes the open scanner. The transport's handle (g_io_scanner) is the
 * one open scanner: an upload closes the loader's and may open the
 * microcode on another device (sc_firmware.c), so no copy of it is kept
 * here, and it is closed once, as ft's main does. */
static void close_scanner(void) {
  if(g_io_scanner != IO_NO_SCANNER) io_close_scanner(g_io_scanner);
  g_io_scanner = IO_NO_SCANNER;
}

/* Opens the scanner again (closing the old handle first); a loader
 * gets its microcode. 0, or -1 (said why). */
static int32_t reopen(void) {
  close_scanner();
  g_is_quiet = g_last_open == NOT_ANSWERED;
  scanner_info info =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, words());
  if(info.device_handle == IO_NO_SCANNER) {
    say(SC_MESSAGE_ERROR, "ftwebd: no scanner answered\n");
    g_is_quiet = false;
    g_last_open = NOT_ANSWERED;
    keep_reason("no scanner answered");
    microcode_note_scanner(MICROCODE_SCANNER_NONE);
    return -1;
  }
  g_is_quiet = false;
  if(g_last_open == NOT_ANSWERED) {
    say(SC_MESSAGE_ERROR, "ftwebd: a scanner answers again\n");
  }
  uint8_t inquiry[SC_KEPT_INQUIRY_LENGTH];
  int32_t inquiry_length = sc_get_kept_inquiry(inquiry);
  /* safe: the kept length is never negative */
  if(ft_is_loader(inquiry, (size_t)inquiry_length)) {
    microcode_note_scanner(MICROCODE_SCANNER_LOADER);
    g_is_quiet = g_last_open == UPLOAD_FAILED;
    int32_t uploaded = upload_microcode();
    g_is_quiet = false;
    if(uploaded != 0) {
      g_last_open = UPLOAD_FAILED;
      return -1;
    }
    g_is_cold = true;
  }
  microcode_note_scanner(MICROCODE_SCANNER_RUNNING);
  g_last_open = OPENED;
  g_is_lost = false;
  return 0;
}

int32_t scanner_open(void) {
  pthread_mutex_lock(&g_scanner_lock);
  int32_t answer = reopen();
  /* the first scan of the process holds the cold time itself */
  if(answer == 0 && g_is_cold) g_first_hold_ms = SCANNER_COLD_HOLD_MS;
  g_is_cold = false;
  pthread_mutex_unlock(&g_scanner_lock);
  return answer;
}

uint32_t scanner_first_hold_ms(void) { return g_first_hold_ms; }

int32_t scanner_bring_up(char reason[MICROCODE_ERROR_MAX]) {
  pthread_mutex_lock(&g_scanner_lock);
  int32_t answer = 0;
  if(g_is_lost) {
    /* the user acted (a new image): this open says what happens, even
     * when the last one failed the same way */
    g_last_open = OPENED;
    answer = reopen();
  }
  if(answer != 0) snprintf(reason, MICROCODE_ERROR_MAX, "%s", g_reason);
  pthread_mutex_unlock(&g_scanner_lock);
  return answer;
}

/* Before a scan: open again if lost. true when the scanner is there. */
static bool is_ready(void) {
  if(g_is_lost && reopen() != 0) return false;
  return true;
}

/* The hold of the next scan: the cold lamp's after an upload. */
static uint32_t next_hold(uint32_t hold_ms) {
  bool is_cold = g_is_cold;
  g_is_cold = false;
  if(is_cold && hold_ms < SCANNER_COLD_HOLD_MS) return SCANNER_COLD_HOLD_MS;
  return hold_ms;
}

/* After a scan: one that failed on its own (not aborted) loses the
 * scanner. */
static void note_outcome(sc_window_outcome outcome,
                         const sc_task_context* task) {
  bool is_aborted = task->abort != NULL && *task->abort != 0;
  if(outcome == SC_WINDOW_FAILED && is_aborted == false) g_is_lost = true;
}

static sc_window_outcome scan_window(void* context, const sc_window* window,
                                     int64_t keep_lines, uint32_t hold_ms,
                                     const sc_task_context* task,
                                     sc_scan_result* result) {
  (void)context;
  pthread_mutex_lock(&g_scanner_lock);
  sc_window_outcome outcome = SC_WINDOW_FAILED;
  if(is_ready()) {
    outcome =
      sc_scan_window(window, keep_lines, next_hold(hold_ms), task, result);
    note_outcome(outcome, task);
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
  if(is_ready()) {
    outcome = sc_scan_preview(keep_lines, next_hold(hold_ms), task, result);
    note_outcome(outcome, task);
  } else {
    memset(result, 0, sizeof *result);
  }
  pthread_mutex_unlock(&g_scanner_lock);
  return outcome;
}

static int32_t park(void* context, sc_message_function* message) {
  (void)context;
  pthread_mutex_lock(&g_scanner_lock);
  int32_t answer = -1;
  if(is_ready()) {
    answer = sc_park(message);
    if(answer != 0) g_is_lost = true;
  }
  pthread_mutex_unlock(&g_scanner_lock);
  return answer;
}

sc_queue_scanner scanner_for_queue(void) {
  sc_queue_scanner scanner;
  memset(&scanner, 0, sizeof scanner);
  scanner.scan_window = scan_window;
  scanner.scan_preview = scan_preview;
  scanner.park = park;
  return scanner;
}

void scanner_close(void) {
  pthread_mutex_lock(&g_scanner_lock);
  close_scanner();
  g_is_lost = true;
  pthread_mutex_unlock(&g_scanner_lock);
}
