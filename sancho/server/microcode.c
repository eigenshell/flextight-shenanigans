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

/* <state>/MICROCOD.3XX at its longest, NUL included */
#define STORED_PATH_MAX 600
/* a string as JSON (sc_body_write_string) at its longest: 6 bytes per byte
 * (\u00xx) at worst, the quotes and the NUL */
#define ESCAPED_MAX(bytes) (6 * (bytes) + 3)
/* an entry's version or models as JSON at its longest (the list's are
 * far shorter) */
#define FIELD_JSON_MAX ESCAPED_MAX(100)
/* the "stored" object as JSON at its longest, NUL included: the hash,
 * the two fields and the names around them */
#define STORED_JSON_MAX (FT_SHA256_HEX_BYTES + 2 * FIELD_JSON_MAX + 64)

/* guards everything below (a leaf lock: nothing is called under it) */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
/* where the image is stored */
static char g_path[STORED_PATH_MAX];
/* what a POST's thread calls */
static microcode_bring_up_function* g_bring_up;
/* the executor a POST's upload is posted to */
static sc_queue* g_queue;
/* told of each change of what GET answers (outside g_lock) */
static sc_events* g_events;
/* an image is stored (in g_path, checked), g_entry its line on the
 * list; read when it is used, never kept in RAM (the Pico port, Part A) */
static bool g_is_stored;
static const ft_microcode_entry* g_entry;
/* what answered at the last open */
static microcode_scanner g_scanner = MICROCODE_SCANNER_NONE;
/* the last upload, and its reason when it failed */
static microcode_upload g_upload = MICROCODE_IDLE;
static char g_error[MICROCODE_ERROR_MAX];
/* a POST is storing its file: another one waits its turn (409) */
static bool g_is_posting;

#ifdef FTWEBD_FAKE
/* ftwebd_fake only, never ftwebd (tests/test_ftwebd_microcode.py): the
 * tests' synthetic image, byte i = ((i * 7 + 3) XOR (i >> 8)) & 0xff,
 * 64 KiB. No MICROCOD file is ever used in a test. */
static const ft_microcode_entry TEST_LIST[] = {
  {"3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4",
   "synthetic (tests only)", "ftio's fake scanner"},
};
#endif

/* The file judged against libft's known list (ftwebd_fake: then the
 * tests' list too). */
static ft_microcode_match check(const uint8_t* image, size_t length) {
  ft_microcode_match match = ft_check_microcode(
    image, length, ft_microcode_known, ft_microcode_known_count);
#ifdef FTWEBD_FAKE
  if(match.result == FT_MICROCODE_UNKNOWN) {
    match = ft_check_microcode(image, length, TEST_LIST,
                               sizeof TEST_LIST / sizeof TEST_LIST[0]);
  }
#endif
  return match;
}

int32_t microcode_init(const char* state_dir,
                       microcode_bring_up_function* bring_up, sc_queue* queue,
                       sc_events* events) {
  g_bring_up = bring_up;
  g_queue = queue;
  g_events = events;
  int written =
    snprintf(g_path, sizeof g_path, "%s/%s", state_dir, FT_MICROCODE_FILE);
  /* safe: written is not negative in the second test */
  if(written < 0 || (size_t)written >= sizeof g_path) {
    fprintf(stderr, "ftwebd: the state folder's path is too long\n");
    return -1;
  }
  struct stat status;
  if(stat(g_path, &status) != 0 && errno == ENOENT) {
    printf(
      "%s: none (the page asks for it when the scanner is in its "
      "loader)\n",
      g_path);
    return 0;
  }
  /* one byte past the image: a longer file is seen */
  uint8_t* image = malloc(FT_MICROCODE_BYTES + 1);
  FILE* file = image != NULL ? fopen(g_path, "rb") : NULL;
  if(file == NULL) {
    fprintf(stderr, "ftwebd: cannot read %s: %s\n", g_path,
            image == NULL ? "out of memory" : strerror(errno));
    free(image);
    return -1;
  }
  size_t length = fread(image, 1, FT_MICROCODE_BYTES + 1, file);
  int is_error = ferror(file);
  fclose(file);
  if(is_error) {
    fprintf(stderr, "ftwebd: cannot read %s: a read error\n", g_path);
    free(image);
    return -1;
  }
  ft_microcode_match match = check(image, length);
  free(image);
  switch(match.result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      fprintf(stderr, "ftwebd: %s is not %d bytes: not used\n", g_path,
              FT_MICROCODE_BYTES);
      return 0;
    case FT_MICROCODE_UNKNOWN:
      fprintf(stderr,
              "ftwebd: %s (sha256 %s) is not on the known list: not used\n",
              g_path, match.sha256);
      return 0;
  }
  pthread_mutex_lock(&g_lock);
  g_entry = match.entry;
  g_is_stored = true;
  pthread_mutex_unlock(&g_lock);
  printf("%s: %s\n", g_path, match.entry->version);
  return 0;
}

bool microcode_copy_stored(uint8_t image[FT_MICROCODE_BYTES]) {
  pthread_mutex_lock(&g_lock);
  bool is_stored = g_is_stored;
  pthread_mutex_unlock(&g_lock);
  if(is_stored == false) return false;
  /* the stored file again, whole and still the one checked */
  FILE* file = fopen(g_path, "rb");
  if(file == NULL) return false;
  size_t length = fread(image, 1, FT_MICROCODE_BYTES, file);
  bool is_longer = fgetc(file) != EOF;
  fclose(file);
  return length == FT_MICROCODE_BYTES &&
         is_longer == false &&
         check(image, length).result == FT_MICROCODE_OK;
}

/* what GET answers changed: the page told (called without g_lock) */
static void tell(void) {
  if(g_events != NULL) sc_events_changed(g_events, SC_EVENTS_MICROCODE);
}

void microcode_note_scanner(microcode_scanner seen) {
  pthread_mutex_lock(&g_lock);
  bool is_new = g_scanner != seen;
  g_scanner = seen;
  pthread_mutex_unlock(&g_lock);
  if(is_new) tell();
}

/* The upload's state and reason; called with the lock held. */
static void set_upload(microcode_upload state, const char* error) {
  g_upload = state;
  g_error[0] = '\0';
  if(state == MICROCODE_FAILED && error != NULL) {
    snprintf(g_error, sizeof g_error, "%s", error);
  }
}

void microcode_note_upload(microcode_upload state, const char* error) {
  pthread_mutex_lock(&g_lock);
  set_upload(state, error);
  pthread_mutex_unlock(&g_lock);
  tell();
}

/* entry as the "stored" object into out: {"sha256","version","models"} */
static void write_entry(const ft_microcode_entry* entry, char* out,
                        size_t capacity) {
  char version[FIELD_JSON_MAX], models[FIELD_JSON_MAX];
  /* the list's texts are short: FIELD_JSON_MAX holds them escaped */
  sc_body_write_string(entry->version, version, sizeof version);
  sc_body_write_string(entry->models, models, sizeof models);
  snprintf(out, capacity, "{\"sha256\":\"%s\",\"version\":%s,\"models\":%s}",
           entry->sha256, version, models);
}

void microcode_get(sc_api_reply* reply) {
  static const char* SCANNERS[] = {"none", "loader", "microcode"};
  static const char* STATES[] = {"idle", "uploading", "failed"};
  char stored[STORED_JSON_MAX];
  char error[ESCAPED_MAX(MICROCODE_ERROR_MAX)];
  pthread_mutex_lock(&g_lock);
  if(g_is_stored) {
    write_entry(g_entry, stored, sizeof stored);
  } else {
    snprintf(stored, sizeof stored, "null");
  }
  if(g_upload == MICROCODE_FAILED) {
    sc_body_write_string(g_error, error, sizeof error);
  } else {
    snprintf(error, sizeof error, "null");
  }
  microcode_scanner scanner = g_scanner;
  microcode_upload upload = g_upload;
  pthread_mutex_unlock(&g_lock);
  sc_api_reply_json(reply, 200,
                    "{\"scanner\":\"%s\",\"stored\":%s,\"state\":\"%s\","
                    "\"error\":%s}",
                    SCANNERS[scanner], stored, STATES[upload], error);
}

/* A POST's job, on the executor: brings the scanner up with the image
 * just stored, then keeps how that went. */
static void bring_up(void* context) {
  (void)context;
  char reason[MICROCODE_ERROR_MAX] = "";
  int32_t answer = -1;
  if(g_bring_up != NULL) answer = g_bring_up(reason);
  pthread_mutex_lock(&g_lock);
  if(answer == 0) {
    set_upload(MICROCODE_IDLE, NULL);
  } else {
    set_upload(MICROCODE_FAILED, reason[0] != '\0' ? reason : "not uploaded");
  }
  pthread_mutex_unlock(&g_lock);
}

void microcode_post(sc_api_reply* reply, const char* body, size_t length,
                    bool has_job) {
  /* safe: the body is bytes; char and uint8_t are the same size */
  ft_microcode_match match = check((const uint8_t*)body, length);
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

  /* one POST at a time, none during a job or an upload */
  pthread_mutex_lock(&g_lock);
  bool is_uploading = g_upload == MICROCODE_UPLOADING;
  bool is_busy = has_job || is_uploading || g_is_posting;
  if(is_busy == false) g_is_posting = true;
  pthread_mutex_unlock(&g_lock);
  if(has_job) {
    sc_api_reply_error(reply, 409, "busy: a task is queued or running");
    return;
  }
  if(is_busy) {
    sc_api_reply_error(reply, 409, "busy: the microcode is being uploaded");
    return;
  }

  if(task_sync_file(g_path, body, length) != 0) {
    pthread_mutex_lock(&g_lock);
    g_is_posting = false;
    pthread_mutex_unlock(&g_lock);
    fprintf(stderr, "ftwebd: cannot write %s\n", g_path);
    sc_api_reply_error(reply, 500, "cannot store the microcode");
    return;
  }
  /* kept, then up to the scanner unless its microcode already runs (the
   * loader is the only one that may get it) */
  pthread_mutex_lock(&g_lock);
  g_entry = match.entry;
  g_is_stored = true;
  bool is_upload_asked = g_scanner != MICROCODE_SCANNER_RUNNING;
  if(is_upload_asked) set_upload(MICROCODE_UPLOADING, NULL);
  g_is_posting = false;
  pthread_mutex_unlock(&g_lock);
  tell();
  printf("%s: stored, %s\n", g_path, match.entry->version);

  /* the executor's next step runs it (a job is refused during one:
   * none can be pending but an upload's, refused above) */
  if(is_upload_asked && sc_queue_post_job(g_queue, bring_up, NULL) == false)
    microcode_note_upload(MICROCODE_FAILED, "cannot start the upload");
  char stored[STORED_JSON_MAX];
  write_entry(match.entry, stored, sizeof stored);
  sc_api_reply_json(reply, 202, "{\"stored\":%s,\"uploading\":%s}", stored,
                    is_upload_asked ? "true" : "false");
}
