/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "microcode.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ft_microcode.h"
#include "http.h"
#include "sc_body.h"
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

static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_stored_path[STORED_PATH_CAPACITY_BYTES];
static microcode_bring_up_function* g_bring_up_on_executor;
static sc_queue* g_executor_queue;
static sc_events* g_events_told_outside_state_lock;
static bool g_is_stored;
static const ft_microcode_entry* g_stored_entry;
static microcode_scanner g_scanner_seen_at_last_open = MICROCODE_SCANNER_NONE;
static microcode_upload g_last_upload = MICROCODE_IDLE;
static char g_last_upload_error[MICROCODE_ERROR_CAPACITY_BYTES];
static bool g_is_a_post_storing_its_file;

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

int32_t microcode_init(const char* state_dir,
                       microcode_bring_up_function* bring_up_on_executor,
                       sc_queue* queue, sc_events* events_told_of_each_change) {
  g_bring_up_on_executor = bring_up_on_executor;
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
  pthread_mutex_lock(&g_state_lock);
  g_stored_entry = match.entry;
  g_is_stored = true;
  pthread_mutex_unlock(&g_state_lock);
  printf("%s: %s\n", g_stored_path, match.entry->version);
  return 0;
}

bool microcode_copy_stored(uint8_t image[FT_MICROCODE_BYTES]) {
  pthread_mutex_lock(&g_state_lock);
  bool is_stored = g_is_stored;
  pthread_mutex_unlock(&g_state_lock);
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

void microcode_note_scanner(microcode_scanner seen_at_open) {
  pthread_mutex_lock(&g_state_lock);
  bool is_new = g_scanner_seen_at_last_open != seen_at_open;
  g_scanner_seen_at_last_open = seen_at_open;
  pthread_mutex_unlock(&g_state_lock);
  if(is_new) tell_page_microcode_changed();
}

static void set_upload_under_state_lock(microcode_upload state,
                                        const char* error_when_failed_or_null) {
  g_last_upload = state;
  g_last_upload_error[0] = '\0';
  if(state == MICROCODE_FAILED && error_when_failed_or_null != NULL) {
    snprintf(g_last_upload_error, sizeof g_last_upload_error, "%s",
             error_when_failed_or_null);
  }
}

void microcode_note_upload(microcode_upload state,
                           const char* error_when_failed_or_null) {
  pthread_mutex_lock(&g_state_lock);
  set_upload_under_state_lock(state, error_when_failed_or_null);
  pthread_mutex_unlock(&g_state_lock);
  tell_page_microcode_changed();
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
  char error[JSON_ESCAPED_CAPACITY_BYTES(MICROCODE_ERROR_CAPACITY_BYTES)];
  pthread_mutex_lock(&g_state_lock);
  if(g_is_stored) {
    write_stored_object_json(g_stored_entry, stored, sizeof stored);
  } else {
    snprintf(stored, sizeof stored, "null");
  }
  if(g_last_upload == MICROCODE_FAILED) {
    sc_body_write_string(g_last_upload_error, error, sizeof error);
  } else {
    snprintf(error, sizeof error, "null");
  }
  microcode_scanner scanner = g_scanner_seen_at_last_open;
  microcode_upload upload = g_last_upload;
  pthread_mutex_unlock(&g_state_lock);
  sc_api_reply_json(reply, 200,
                    "{\"scanner\":\"%s\",\"stored\":%s,\"state\":\"%s\","
                    "\"error\":%s}",
                    SCANNERS[scanner], stored, STATES[upload], error);
}

static void bring_up_job_on_executor(void* context) {
  (void)context;
  char reason[MICROCODE_ERROR_CAPACITY_BYTES] = "";
  int32_t answer = -1;
  if(g_bring_up_on_executor != NULL) answer = g_bring_up_on_executor(reason);
  pthread_mutex_lock(&g_state_lock);
  if(answer == 0) {
    set_upload_under_state_lock(MICROCODE_IDLE, NULL);
  } else {
    set_upload_under_state_lock(MICROCODE_FAILED,
                                reason[0] != '\0' ? reason : "not uploaded");
  }
  pthread_mutex_unlock(&g_state_lock);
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

  pthread_mutex_lock(&g_state_lock);
  bool is_uploading = g_last_upload == MICROCODE_UPLOADING;
  bool is_busy = has_job_read_before_the_call ||
                 is_uploading ||
                 g_is_a_post_storing_its_file;
  if(is_busy == false) g_is_a_post_storing_its_file = true;
  pthread_mutex_unlock(&g_state_lock);
  if(has_job_read_before_the_call) {
    sc_api_reply_error(reply, 409, "busy: a task is queued or running");
    return;
  }
  if(is_busy) {
    sc_api_reply_error(reply, 409, "busy: the microcode is being uploaded");
    return;
  }

  if(task_sync_file(g_stored_path, body, length_bytes) != 0) {
    pthread_mutex_lock(&g_state_lock);
    g_is_a_post_storing_its_file = false;
    pthread_mutex_unlock(&g_state_lock);
    fprintf(stderr, "ftwebd: cannot write %s\n", g_stored_path);
    sc_api_reply_error(reply, 500, "cannot store the microcode");
    return;
  }
  pthread_mutex_lock(&g_state_lock);
  g_stored_entry = match.entry;
  g_is_stored = true;
  bool is_upload_asked =
    g_scanner_seen_at_last_open != MICROCODE_SCANNER_RUNNING;
  if(is_upload_asked) set_upload_under_state_lock(MICROCODE_UPLOADING, NULL);
  g_is_a_post_storing_its_file = false;
  pthread_mutex_unlock(&g_state_lock);
  tell_page_microcode_changed();
  printf("%s: stored, %s\n", g_stored_path, match.entry->version);

  if(is_upload_asked &&
     sc_queue_post_job(g_executor_queue, bring_up_job_on_executor, NULL) ==
       false)
    microcode_note_upload(MICROCODE_FAILED, "cannot start the upload");
  char stored[STORED_JSON_CAPACITY_BYTES];
  write_stored_object_json(match.entry, stored, sizeof stored);
  sc_api_reply_json(reply, 202, "{\"stored\":%s,\"uploading\":%s}", stored,
                    is_upload_asked ? "true" : "false");
}
