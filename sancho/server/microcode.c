/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "microcode.h"

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ft_microcode.h"
#include "ft_upload.h"
#include "http.h"
#include "io_host.h"
#include "sc_body.h"
#include "sc_scanner.h"
#include "sc_thread.h"
#include "task.h"

#define STORED_PATH_CAPACITY_BYTES 600
#define JSON_ESCAPE_BYTES_PER_BYTE_AT_WORST 6
#define JSON_QUOTES_AND_NUL_BYTES 3
#define JSON_ESCAPED_CAPACITY_BYTES(bytes) \
  (JSON_ESCAPE_BYTES_PER_BYTE_AT_WORST * (bytes) + JSON_QUOTES_AND_NUL_BYTES)
#define ENTRY_FIELD_TEXT_MAX_BYTES 100
#define FIELD_JSON_CAPACITY_BYTES \
  JSON_ESCAPED_CAPACITY_BYTES(ENTRY_FIELD_TEXT_MAX_BYTES)
#define STORED_JSON_NAMES_AND_PUNCTUATION_BYTES 64
#define STORED_JSON_CAPACITY_BYTES \
  (FT_SHA256_HEX_BYTES +           \
   2 * FIELD_JSON_CAPACITY_BYTES + \
   STORED_JSON_NAMES_AND_PUNCTUATION_BYTES)
#define READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE (FT_MICROCODE_BYTES + 1)
#define MESSAGE_CAPACITY_BYTES (IO_PATH_MAX + 512)

static sc_lock g_state_lock;
static char g_stored_path[STORED_PATH_CAPACITY_BYTES];
static sc_queue* g_executor_queue;
static sc_events* g_events_told_outside_state_lock;
static bool g_is_stored;
static const ft_microcode_entry* g_stored_entry;
static sc_scanner_seen g_scanner_seen_at_last_open = SC_SCANNER_SEEN_NONE;
static sc_scanner_upload g_last_upload = SC_SCANNER_UPLOAD_IDLE;
static char g_last_upload_error[SC_SCANNER_REASON_BYTES];
static bool g_is_a_post_storing_its_file;

typedef struct image_source {
  const char* microcode_path_or_null;
  sc_message_target message;
  uint8_t* lent_image_or_null;
  bool is_refusal_said_already;
} image_source;

static image_source g_image_source;

#ifdef FTWEBD_FAKE
static const ft_microcode_entry SYNTHETIC_TEST_IMAGE_LIST[] = {
  {"3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4",
   "synthetic (tests only)", "ftio's fake scanner"},
};
#endif

static ft_microcode_match check_against_known_lists(const uint8_t* image,
                                                    size_t length) {
  ft_microcode_match match = ft_check_microcode(
    image, length, ft_microcode_tested, ft_microcode_tested_count);
#ifdef FTWEBD_FAKE
  if(match.result == FT_MICROCODE_UNKNOWN) {
    match = ft_check_microcode(
      image, length, SYNTHETIC_TEST_IMAGE_LIST,
      sizeof SYNTHETIC_TEST_IMAGE_LIST / sizeof SYNTHETIC_TEST_IMAGE_LIST[0]);
  }
#endif
  return match;
}

int32_t microcode_init(const char* state_dir, sc_queue* queue,
                       sc_events* events_told_of_each_change) {
  sc_lock_init(&g_state_lock, "microcode state", SC_LOCK_HELD_ALONE);
  g_executor_queue = queue;
  g_events_told_outside_state_lock = events_told_of_each_change;
  int written = snprintf(g_stored_path, sizeof g_stored_path, "%s/%s",
                         state_dir, FT_MICROCODE_FILE);
  if(written < 0 || (size_t)written >= sizeof g_stored_path) {
    fprintf(stderr, "ftwebd: the state folder's path is too long\n");
    return -1;
  }
  struct stat status;
  if(stat(g_stored_path, &status) != 0 && errno == ENOENT) {
    printf(
      "%s: none (the page asks for it when the scanner is in its "
      "loader)\n",
      g_stored_path);
    return 0;
  }
  uint8_t* image = malloc(READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE);
  FILE* file = image != NULL ? fopen(g_stored_path, "rb") : NULL;
  if(file == NULL) {
    fprintf(stderr, "ftwebd: cannot read %s: %s\n", g_stored_path,
            image == NULL ? "out of memory" : strerror(errno));
    free(image);
    return -1;
  }
  size_t length = fread(image, 1, READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE, file);
  int is_error = ferror(file);
  fclose(file);
  if(is_error) {
    fprintf(stderr, "ftwebd: cannot read %s: a read error\n", g_stored_path);
    free(image);
    return -1;
  }
  ft_microcode_match match = check_against_known_lists(image, length);
  free(image);
  switch(match.result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      fprintf(stderr, "ftwebd: %s is not %d bytes: not used\n", g_stored_path,
              FT_MICROCODE_BYTES);
      return 0;
    case FT_MICROCODE_UNKNOWN:
      fprintf(stderr,
              "ftwebd: %s (sha256 %s) is not on the known list: not used\n",
              g_stored_path, match.sha256);
      return 0;
  }
  sc_lock_take(&g_state_lock);
  g_stored_entry = match.entry;
  g_is_stored = true;
  sc_lock_give(&g_state_lock);
  printf("%s: %s\n", g_stored_path, match.entry->version);
  return 0;
}

static bool copy_stored_image(uint8_t image[FT_MICROCODE_BYTES]) {
  sc_lock_take(&g_state_lock);
  bool is_stored = g_is_stored;
  sc_lock_give(&g_state_lock);
  if(is_stored == false) return false;
  FILE* file = fopen(g_stored_path, "rb");
  if(file == NULL) return false;
  size_t length = fread(image, 1, FT_MICROCODE_BYTES, file);
  bool is_longer = fgetc(file) != EOF;
  fclose(file);
  return length == FT_MICROCODE_BYTES &&
         is_longer == false &&
         check_against_known_lists(image, length).result == FT_MICROCODE_OK;
}

static void tell_page_microcode_changed(void) {
  if(g_events_told_outside_state_lock != NULL) {
    sc_events_changed(g_events_told_outside_state_lock,
                      SC_EVENTS_SETUP_MICROCODE);
  }
}

static void note_seen(void* context, sc_scanner_seen seen_at_open) {
  (void)context;
  sc_lock_take(&g_state_lock);
  bool is_new = g_scanner_seen_at_last_open != seen_at_open;
  g_scanner_seen_at_last_open = seen_at_open;
  sc_lock_give(&g_state_lock);
  if(is_new) tell_page_microcode_changed();
}

static void set_upload_under_state_lock(sc_scanner_upload state,
                                        const char* error_when_failed_or_null) {
  g_last_upload = state;
  g_last_upload_error[0] = '\0';
  if(state == SC_SCANNER_UPLOAD_FAILED && error_when_failed_or_null != NULL) {
    snprintf(g_last_upload_error, sizeof g_last_upload_error, "%s",
             error_when_failed_or_null);
  }
}

static void note_upload(void* context, sc_scanner_upload state,
                        const char* error_when_failed_or_null) {
  (void)context;
  sc_lock_take(&g_state_lock);
  set_upload_under_state_lock(state, error_when_failed_or_null);
  sc_lock_give(&g_state_lock);
  tell_page_microcode_changed();
}

static void say_arguments(const char* format, va_list arguments) {
  const sc_message_target* message = &g_image_source.message;
  if(message->function == NULL) return;
  char text[MESSAGE_CAPACITY_BYTES];
  vsnprintf(text, sizeof text, format, arguments);
  message->function(message->context, SC_MESSAGE_ERROR, text);
}

static void say(const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  say_arguments(format, arguments);
  va_end(arguments);
}

static void say_refusal_once_in_a_row(const char* format, ...) {
  if(g_image_source.is_refusal_said_already) return;
  va_list arguments;
  va_start(arguments, format);
  say_arguments(format, arguments);
  va_end(arguments);
}

static int32_t find_first_openable_microcode_path(
  char path[FT_UPLOAD_PATH_BYTES]) {
  static char candidates[2][FT_UPLOAD_PATH_BYTES];
  char exe[IO_PATH_MAX + 1];
  io_own_exe_path(exe);
  uint32_t count = ft_find_microcode_paths(
    g_image_source.microcode_path_or_null, exe, candidates);
  for(uint32_t index = 0; index < count; index++) {
    FILE* file = fopen(candidates[index], "rb");
    if(file == NULL) continue;
    fclose(file);
    memcpy(path, candidates[index], FT_UPLOAD_PATH_BYTES);
    return 0;
  }
  say_refusal_once_in_a_row("ftwebd: no microcode file. Tried:\n");
  for(uint32_t index = 0; index < count; index++) {
    say_refusal_once_in_a_row("  %s\n", candidates[index]);
  }
  say_refusal_once_in_a_row(
    "Pick %s on the page, put it beside ftwebd or give --microcode PATH.\n",
    FT_MICROCODE_FILE);
  return -1;
}

static int32_t read_microcode_file_checking_size_only(
  uint8_t image[FT_MICROCODE_BYTES]) {
  char path[FT_UPLOAD_PATH_BYTES];
  if(find_first_openable_microcode_path(path) != 0) return -1;
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    say_refusal_once_in_a_row("%s: %s\n", path, strerror(errno));
    return -1;
  }
  size_t length = fread(image, 1, FT_MICROCODE_BYTES, file);
  int byte_past_the_image = fgetc(file);
  fclose(file);
  if(length != FT_MICROCODE_BYTES || byte_past_the_image != EOF) {
    say_refusal_once_in_a_row("%s is not %d bytes (MICROCOD.3XX)\n", path,
                              FT_MICROCODE_BYTES);
    return -1;
  }
  say("ftwebd: microcode %s\n", path);
  return 0;
}

static const uint8_t* borrow_stored_image_else_file(
  void* context, char reason[SC_SCANNER_REASON_BYTES]) {
  (void)context;
  uint8_t* image = malloc(FT_MICROCODE_BYTES);
  if(image == NULL) {
    snprintf(reason, SC_SCANNER_REASON_BYTES,
             "no microcode to upload: out of memory");
    return NULL;
  }
  if(copy_stored_image(image)) {
    say("ftwebd: microcode: the stored image\n");
  } else if(read_microcode_file_checking_size_only(image) != 0) {
    free(image);
    g_image_source.is_refusal_said_already = true;
    snprintf(reason, SC_SCANNER_REASON_BYTES,
             "no microcode to upload: none stored, no MICROCOD.3XX file");
    return NULL;
  }
  g_image_source.is_refusal_said_already = false;
  g_image_source.lent_image_or_null = image;
  return image;
}

static void give_back_image(void* context, const uint8_t* image) {
  (void)context;
  (void)image;
  free(g_image_source.lent_image_or_null);
  g_image_source.lent_image_or_null = NULL;
}

sc_scanner_image microcode_image(
  const char* microcode_path_or_null_outliving_the_run,
  sc_message_target message) {
  memset(&g_image_source, 0, sizeof g_image_source);
  g_image_source.microcode_path_or_null =
    microcode_path_or_null_outliving_the_run;
  g_image_source.message = message;
  sc_scanner_image image = {NULL, borrow_stored_image_else_file,
                            give_back_image};
  return image;
}

sc_scanner_watcher microcode_watcher(void) {
  sc_scanner_watcher watcher = {NULL, note_seen, note_upload};
  return watcher;
}

static void write_stored_object_json(const ft_microcode_entry* entry, char* out,
                                     size_t capacity) {
  char version[FIELD_JSON_CAPACITY_BYTES], models[FIELD_JSON_CAPACITY_BYTES];
  sc_body_write_string(entry->version, version, sizeof version);
  sc_body_write_string(entry->models_tested_on, models, sizeof models);
  snprintf(out, capacity, "{\"sha256\":\"%s\",\"version\":%s,\"models\":%s}",
           entry->file_sha256_lower_hex, version, models);
}

void microcode_get(sc_api_reply* reply) {
  static const char* SCANNERS[] = {"none", "loader", "microcode"};
  static const char* STATES[] = {"idle", "uploading", "failed"};
  char stored[STORED_JSON_CAPACITY_BYTES];
  char error[JSON_ESCAPED_CAPACITY_BYTES(SC_SCANNER_REASON_BYTES)];
  sc_lock_take(&g_state_lock);
  if(g_is_stored) {
    write_stored_object_json(g_stored_entry, stored, sizeof stored);
  } else {
    snprintf(stored, sizeof stored, "null");
  }
  if(g_last_upload == SC_SCANNER_UPLOAD_FAILED) {
    sc_body_write_string(g_last_upload_error, error, sizeof error);
  } else {
    snprintf(error, sizeof error, "null");
  }
  sc_scanner_seen scanner = g_scanner_seen_at_last_open;
  sc_scanner_upload upload = g_last_upload;
  sc_lock_give(&g_state_lock);
  sc_api_reply_json(reply, 200,
                    "{\"scanner\":\"%s\",\"stored\":%s,\"state\":\"%s\","
                    "\"error\":%s}",
                    SCANNERS[scanner], stored, STATES[upload], error);
}

static void bring_up_job_on_executor(void* context) {
  (void)context;
  char reason[SC_SCANNER_REASON_BYTES] = "";
  int32_t answer = sc_scanner_bring_up(reason);
  sc_lock_take(&g_state_lock);
  if(answer == 0) {
    set_upload_under_state_lock(SC_SCANNER_UPLOAD_IDLE, NULL);
  } else {
    set_upload_under_state_lock(SC_SCANNER_UPLOAD_FAILED,
                                reason[0] != '\0' ? reason : "not uploaded");
  }
  sc_lock_give(&g_state_lock);
}

void microcode_post(sc_api_reply* reply, const char* body, size_t length_bytes,
                    bool has_job_read_before_the_call) {
  const uint8_t* body_bytes = (const uint8_t*)body;
  ft_microcode_match match =
    check_against_known_lists(body_bytes, length_bytes);
  switch(match.result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      sc_api_reply_json(reply, 400, "{\"error\":\"size\",\"size\":%lu}",
                        (unsigned long)length_bytes);
      return;
    case FT_MICROCODE_UNKNOWN:
      sc_api_reply_json(reply, 422, "{\"error\":\"unknown\",\"sha256\":\"%s\"}",
                        match.sha256);
      return;
  }

  sc_lock_take(&g_state_lock);
  bool is_uploading = g_last_upload == SC_SCANNER_UPLOAD_RUNNING;
  bool is_busy = has_job_read_before_the_call ||
                 is_uploading ||
                 g_is_a_post_storing_its_file;
  if(is_busy == false) g_is_a_post_storing_its_file = true;
  sc_lock_give(&g_state_lock);
  if(has_job_read_before_the_call) {
    sc_api_reply_error(reply, 409, "busy: a task is queued or running");
    return;
  }
  if(is_busy) {
    sc_api_reply_error(reply, 409, "busy: the microcode is being uploaded");
    return;
  }

  if(task_sync_file(g_stored_path, body, length_bytes) != 0) {
    sc_lock_take(&g_state_lock);
    g_is_a_post_storing_its_file = false;
    sc_lock_give(&g_state_lock);
    fprintf(stderr, "ftwebd: cannot write %s\n", g_stored_path);
    sc_api_reply_error(reply, 500, "cannot store the microcode");
    return;
  }
  sc_lock_take(&g_state_lock);
  g_stored_entry = match.entry;
  g_is_stored = true;
  bool is_upload_asked = g_scanner_seen_at_last_open != SC_SCANNER_SEEN_RUNNING;
  if(is_upload_asked)
    set_upload_under_state_lock(SC_SCANNER_UPLOAD_RUNNING, NULL);
  g_is_a_post_storing_its_file = false;
  sc_lock_give(&g_state_lock);
  tell_page_microcode_changed();
  printf("%s: stored, %s\n", g_stored_path, match.entry->version);

  if(is_upload_asked &&
     sc_queue_post_job(g_executor_queue, bring_up_job_on_executor, NULL) ==
       false)
    note_upload(NULL, SC_SCANNER_UPLOAD_FAILED, "cannot start the upload");
  char stored[STORED_JSON_CAPACITY_BYTES];
  write_stored_object_json(match.entry, stored, sizeof stored);
  sc_api_reply_json(reply, 202, "{\"stored\":%s,\"uploading\":%s}", stored,
                    is_upload_asked ? "true" : "false");
}
