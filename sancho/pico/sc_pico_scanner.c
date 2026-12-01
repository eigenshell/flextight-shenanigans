/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_scanner.h. ftwebd's scanner.c and microcode.c, without files
 * and without a scanner lock (every SCSI call is the executor's: one at
 * a time by construction). The microcode's state is read by core 0 (a
 * GET) while the executor changes it: that has its own lock. */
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

/* a message's text at its longest */
#define MESSAGE_MAX 512
/* a failed upload's reason at its longest, NUL included */
#define ERROR_MAX 200
/* a string as JSON (sc_body_write_string) at its longest: 6 bytes per
 * byte (\u00xx) at worst, the quotes and the NUL */
#define ESCAPED_MAX(bytes) (6 * (bytes) + 3)
#define FIELD_JSON_MAX ESCAPED_MAX(100)
#define STORED_JSON_MAX (FT_SHA256_HEX_BYTES + 2 * FIELD_JSON_MAX + 64)

/* What answered at the last open. */
typedef enum { SCANNER_NONE, SCANNER_LOADER, SCANNER_RUNNING } seen_scanner;

/* The last upload of an image. */
typedef enum { UPLOAD_IDLE, UPLOAD_UPLOADING, UPLOAD_FAILED } upload_state;

/* How the last reopen ended: only the changes are said. */
typedef enum { OPENED, NOT_ANSWERED, UPLOAD_REFUSED } open_state;

static struct {
  const sc_flash* data;
  sc_message_function* message;
  sc_queue* queue;
  /* told of each change of what GET /setup/microcode answers (outside
   * the lock) */
  sc_events* events;
  /* the executor's own (no lock: one SCSI call at a time) */
  bool is_lost;
  bool is_cold;
  bool is_quiet;
  open_state last_open;
  char reason[ERROR_MAX];
  /* guards what follows: core 0's GET and POST, the executor's notes */
  sc_lock lock;
  bool is_stored;
  const ft_microcode_entry* entry;
  seen_scanner scanner;
  upload_state upload;
  char error[ERROR_MAX];
  bool is_posting;
} S;

/* --- the stored image, in place */

/* the scanner section's record (sc_microcode_store.h's place) */
static sc_record section(void) {
  sc_record record = {S.data, SC_MICROCODE_STORE_OFFSET,
                      SC_MICROCODE_STORE_COPY_BYTES};
  return record;
}

/* the stored image (FT_MICROCODE_BYTES) where the flash maps it, checked
 * again; NULL: none, or it fails the check. entry receives its line. */
static const uint8_t* find_stored(const ft_microcode_entry** entry) {
  sc_record record = section();
  uint32_t at = 0, length = 0;
  if(S.data == NULL || S.data->size == 0) return NULL;
  if(sc_record_locate(&record, &at, &length) != SC_RECORD_FOUND) return NULL;
  if(length != FT_MICROCODE_BYTES) return NULL;
  const uint8_t* image = sc_pico_flash_mapped(S.data, at);
  ft_microcode_match match = ft_check_microcode(
    image, length, ft_microcode_known, ft_microcode_known_count);
  if(match.result != FT_MICROCODE_OK) return NULL;
  if(entry != NULL) *entry = match.entry;
  return image;
}

/* what GET answers changed: the page told (called without the lock) */
static void tell(void) {
  if(S.events != NULL) sc_events_changed(S.events, SC_EVENTS_MICROCODE);
}

static void note_scanner(seen_scanner seen) {
  sc_lock_take(&S.lock);
  bool is_new = S.scanner != seen;
  S.scanner = seen;
  sc_lock_give(&S.lock);
  if(is_new) tell();
}

/* called with the lock held */
static void set_upload(upload_state state, const char* error) {
  S.upload = state;
  S.error[0] = '\0';
  if(state == UPLOAD_FAILED && error != NULL)
    snprintf(S.error, sizeof S.error, "%s", error);
}

static void note_upload(upload_state state, const char* error) {
  sc_lock_take(&S.lock);
  set_upload(state, error);
  sc_lock_give(&S.lock);
  tell();
}

/* --- the scanner (the executor's) */

static sc_message_function* words(void) {
  return S.is_quiet ? NULL : S.message;
}

static void say(const char* format, ...) {
  if(S.message == NULL || S.is_quiet) return;
  char text[MESSAGE_MAX];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  S.message(SC_MESSAGE_ERROR, text);
}

static void keep_reason(const char* reason) {
  snprintf(S.reason, sizeof S.reason, "%s", reason);
}

static void fail_upload(const char* reason) {
  keep_reason(reason);
  note_upload(UPLOAD_FAILED, reason);
}

/* The loader gets the stored image. 0, or -1 (said why, kept). */
static int32_t upload_microcode(void) {
  say(
    "sancho: the scanner is in its loader (after a power-up): uploading "
    "its microcode\n");
  const uint8_t* image = find_stored(NULL);
  if(image == NULL) {
    keep_reason(
      "no microcode to upload: none stored (pick MICROCOD.3XX on "
      "the page)");
    note_upload(UPLOAD_FAILED, S.reason);
    return -1;
  }
  note_upload(UPLOAD_UPLOADING, NULL);
  sc_upload_result result =
    sc_upload_microcode(image, FT_MICROCODE_BYTES, words(), NULL);
  switch(result) {
    case SC_UPLOAD_DONE:
      say("sancho: microcode running\n");
      note_upload(UPLOAD_IDLE, NULL);
      return 0;
    case SC_UPLOAD_FAILED:
    case SC_UPLOAD_BAD_IMAGE:
      say("sancho: the microcode upload failed\n");
      fail_upload("the microcode upload failed");
      return -1;
    case SC_UPLOAD_NO_ANSWER:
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
  if(g_io_scanner != IO_NO_SCANNER) io_close_scanner(g_io_scanner);
  g_io_scanner = IO_NO_SCANNER;
}

/* Opens the scanner again; a loader gets its microcode. 0, or -1. */
static int32_t reopen(void) {
  close_scanner();
  S.is_quiet = S.last_open == NOT_ANSWERED;
  scanner_info info =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, words());
  if(info.device_handle == IO_NO_SCANNER) {
    say("sancho: no scanner answered\n");
    S.is_quiet = false;
    S.last_open = NOT_ANSWERED;
    keep_reason("no scanner answered");
    note_scanner(SCANNER_NONE);
    return -1;
  }
  S.is_quiet = false;
  if(S.last_open == NOT_ANSWERED) say("sancho: a scanner answers again\n");
  uint8_t inquiry[SC_KEPT_INQUIRY_LENGTH];
  int32_t inquiry_length = sc_get_kept_inquiry(inquiry);
  /* safe: the kept length is never negative */
  if(ft_is_loader(inquiry, (size_t)inquiry_length)) {
    note_scanner(SCANNER_LOADER);
    S.is_quiet = S.last_open == UPLOAD_REFUSED;
    int32_t uploaded = upload_microcode();
    S.is_quiet = false;
    if(uploaded != 0) {
      S.last_open = UPLOAD_REFUSED;
      return -1;
    }
    S.is_cold = true;
  }
  note_scanner(SCANNER_RUNNING);
  S.last_open = OPENED;
  S.is_lost = false;
  return 0;
}

static bool is_ready(void) {
  if(S.is_lost && reopen() != 0) return false;
  return true;
}

static uint32_t next_hold(uint32_t hold_ms) {
  bool is_cold = S.is_cold;
  S.is_cold = false;
  if(is_cold && hold_ms < SC_PICO_SCANNER_COLD_HOLD_MS)
    return SC_PICO_SCANNER_COLD_HOLD_MS;
  return hold_ms;
}

static void note_outcome(sc_window_outcome outcome,
                         const sc_task_context* task) {
  bool is_aborted = task->abort != NULL && *task->abort != 0;
  if(outcome == SC_WINDOW_FAILED && is_aborted == false) S.is_lost = true;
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
  sc_window_outcome outcome =
    sc_scan_window(window, keep_lines, next_hold(hold_ms), task, result);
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
  sc_window_outcome outcome =
    sc_scan_preview(keep_lines, next_hold(hold_ms), task, result);
  note_outcome(outcome, task);
  return outcome;
}

static int32_t park(void* context, sc_message_function* message) {
  (void)context;
  if(is_ready() == false) return -1;
  int32_t answer = sc_park(message);
  if(answer != 0) S.is_lost = true;
  return answer;
}

/* the executor's job: the scanner opened (a loader: the upload) */
static void open_job(void* context) {
  (void)context;
  if(reopen() != 0) say("sancho: no scanner yet; each task tries again\n");
}

/* a POST's job: brought up with the image just stored, unless open */
static void bring_up_job(void* context) {
  (void)context;
  int32_t answer = 0;
  if(S.is_lost) {
    /* the user acted: this open says what happens */
    S.last_open = OPENED;
    answer = reopen();
  }
  sc_lock_take(&S.lock);
  if(answer == 0) {
    set_upload(UPLOAD_IDLE, NULL);
  } else {
    set_upload(UPLOAD_FAILED, S.reason[0] != '\0' ? S.reason : "not uploaded");
  }
  sc_lock_give(&S.lock);
  tell();
}

/* --- the public functions */

void sc_pico_scanner_init(const sc_flash* data, sc_message_function* message,
                          sc_events* events) {
  memset(&S, 0, sizeof S);
  S.data = data;
  S.message = message;
  S.events = events;
  S.is_lost = true;
  S.last_open = OPENED;
  sc_lock_init(&S.lock);
  const ft_microcode_entry* entry = NULL;
  if(find_stored(&entry) != NULL) {
    S.is_stored = true;
    S.entry = entry;
    printf("sancho: microcode stored: %s\n", entry->version);
  } else {
    printf("sancho: no microcode stored\n");
  }
}

void sc_pico_scanner_start(sc_queue* queue) {
  S.queue = queue;
  if(sc_queue_post_job(queue, open_job, NULL) == false)
    printf("sancho: cannot post the scanner's first open\n");
}

sc_queue_scanner sc_pico_scanner_for_queue(void) {
  sc_queue_scanner scanner;
  memset(&scanner, 0, sizeof scanner);
  scanner.scan_window = scan_window;
  scanner.scan_preview = scan_preview;
  scanner.park = park;
  return scanner;
}

static void write_entry(const ft_microcode_entry* entry, char* out,
                        size_t capacity) {
  char version[FIELD_JSON_MAX], models[FIELD_JSON_MAX];
  sc_body_write_string(entry->version, version, sizeof version);
  sc_body_write_string(entry->models, models, sizeof models);
  snprintf(out, capacity, "{\"sha256\":\"%s\",\"version\":%s,\"models\":%s}",
           entry->sha256, version, models);
}

void sc_pico_scanner_get_microcode(sc_api_reply* reply) {
  static const char* SCANNERS[] = {"none", "loader", "microcode"};
  static const char* STATES[] = {"idle", "uploading", "failed"};
  char stored[STORED_JSON_MAX];
  char error[ESCAPED_MAX(ERROR_MAX)];
  sc_lock_take(&S.lock);
  if(S.is_stored) {
    write_entry(S.entry, stored, sizeof stored);
  } else {
    snprintf(stored, sizeof stored, "null");
  }
  if(S.upload == UPLOAD_FAILED) {
    sc_body_write_string(S.error, error, sizeof error);
  } else {
    snprintf(error, sizeof error, "null");
  }
  seen_scanner scanner = S.scanner;
  upload_state upload = S.upload;
  sc_lock_give(&S.lock);
  sc_api_reply_json(reply, 200,
                    "{\"scanner\":\"%s\",\"stored\":%s,\"state\":\"%s\","
                    "\"error\":%s}",
                    SCANNERS[scanner], stored, STATES[upload], error);
}

void sc_pico_scanner_post_microcode(sc_api_reply* reply, const char* body,
                                    size_t length, bool has_job) {
  ft_microcode_match match;
  /* safe: the body is bytes; char and uint8_t are the same size */
  const uint8_t* image = (const uint8_t*)body;
  match = ft_check_microcode(image, length, ft_microcode_known,
                             ft_microcode_known_count);
  switch(match.result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      sc_api_reply_json(reply, 400, "{\"error\":\"size\",\"size\":%lu}",
                        (unsigned long)length);
      return;
    case FT_MICROCODE_UNKNOWN:
      sc_api_reply_json(reply, 422, "{\"error\":\"unknown\",\"sha256\":\"%s\"}",
                        match.sha256);
      return;
  }
  sc_lock_take(&S.lock);
  bool is_busy = has_job || S.upload == UPLOAD_UPLOADING || S.is_posting;
  if(is_busy == false) S.is_posting = true;
  sc_lock_give(&S.lock);
  if(has_job) {
    sc_api_reply_error(reply, 409, "busy: a task is queued or running");
    return;
  }
  if(is_busy) {
    sc_api_reply_error(reply, 409, "busy: the microcode is being uploaded");
    return;
  }
  /* written on core 0 (the executor is idle: no job, no upload); the
   * check runs again inside */
  ft_microcode_match saved_match;
  sc_microcode_saved saved =
    sc_microcode_store_save(S.data, image, (uint32_t)length, ft_microcode_known,
                            ft_microcode_known_count, &saved_match);
  if(saved != SC_MICROCODE_SAVED) {
    sc_lock_take(&S.lock);
    S.is_posting = false;
    sc_lock_give(&S.lock);
    printf("sancho: cannot store the microcode\n");
    sc_api_reply_error(reply, 500, "cannot store the microcode");
    return;
  }
  sc_lock_take(&S.lock);
  S.entry = match.entry;
  S.is_stored = true;
  bool is_upload_asked = S.scanner != SCANNER_RUNNING;
  if(is_upload_asked) set_upload(UPLOAD_UPLOADING, NULL);
  S.is_posting = false;
  sc_lock_give(&S.lock);
  tell();
  printf("sancho: microcode stored, %s\n", match.entry->version);
  if(is_upload_asked &&
     sc_queue_post_job(S.queue, bring_up_job, NULL) == false) {
    note_upload(UPLOAD_FAILED, "cannot start the upload");
  }
  char stored[STORED_JSON_MAX];
  write_entry(match.entry, stored, sizeof stored);
  sc_api_reply_json(reply, 202, "{\"stored\":%s,\"uploading\":%s}", stored,
                    is_upload_asked ? "true" : "false");
}
