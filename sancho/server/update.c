/* SPDX-License-Identifier: GPL-2.0-or-later */
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "update.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "control.h"
#include "http.h"
#include "sc_body.h"
#include "sc_flash.h"
#include "sc_queue.h"
#include "sc_update.h"
#include "sc_update_psa.h"
#include "sc_version.h"

#define SLOT_SECTOR_BYTES 4096
#define SLOT_PAGE_BYTES 256
#define PICO_2_W_SLOT_SECTORS 448
#define SLOT_BYTES (PICO_2_W_SLOT_SECTORS * SLOT_SECTOR_BYTES)
#define FAKE_RECHECK_ON_STATUS_READ_AFTER_MS 10000
#define DOWNLOAD_CHUNK_BYTES_NOT_WHOLE_PAGES 3000
typedef char download_chunk_fits_uint32
  [DOWNLOAD_CHUNK_BYTES_NOT_WHOLE_PAGES <= UINT32_MAX ? 1 : -1];
#define DOWNLOAD_PAUSE_MS 3
#define VERIFY_STEP_PAUSE_MS 20
#define READY_LASTS_BEFORE_RESTART_MS 2000
#define IDLE_GATE_POLL_MS 250
#define PATH_MAX_BYTES 600
#define PUBLIC_KEY_HEX_DIGITS (2 * SC_UPDATE_PUBLIC_KEY_BYTES)
#define PUBLIC_KEY_FILE_NEWLINE_ROOM_BYTES 8
#define PUBLIC_KEY_FILE_MAX \
  (PUBLIC_KEY_HEX_DIGITS + PUBLIC_KEY_FILE_NEWLINE_ROOM_BYTES)
#define MANIFEST_READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE \
  (SC_UPDATE_MANIFEST_MAX + 1)

static pthread_mutex_t g_update_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_is_on;
static const char* g_update_folder;
static uint8_t g_public_key[SC_UPDATE_PUBLIC_KEY_BYTES];
static sc_update_psa g_psa;
static uint8_t g_slot_bytes[SLOT_BYTES];
static sc_flash g_slot;
static char g_current_version[SC_UPDATE_VERSION_MAX];
static sc_update_config g_config;
static sc_update g_update;
static uint32_t g_last_check_ms;
static char g_image_path[PATH_MAX_BYTES];

static void sleep_ms(uint32_t milliseconds) {
  struct timespec wait;
  wait.tv_sec = milliseconds / 1000;
  wait.tv_nsec = (long)(milliseconds % 1000) * 1000000L;
  nanosleep(&wait, NULL);
}

static bool is_inside_slot(uint32_t offset, uint32_t length) {
  return offset <= SLOT_BYTES && length <= SLOT_BYTES - offset;
}

static int32_t slot_read(void* ctx, uint32_t offset, void* out,
                         uint32_t length) {
  (void)ctx;
  if(is_inside_slot(offset, length) == false) return -1;
  memcpy(out, g_slot_bytes + offset, length);
  return 0;
}

static int32_t slot_erase(void* ctx, uint32_t offset, uint32_t length) {
  (void)ctx;
  if(is_inside_slot(offset, length) == false ||
     offset % SLOT_SECTOR_BYTES != 0 ||
     length % SLOT_SECTOR_BYTES != 0) {
    return -1;
  }
  memset(g_slot_bytes + offset, 0xFF, length);
  return 0;
}

static void program_like_flash_by_clearing_bits_only(uint32_t offset,
                                                     const uint8_t* bytes,
                                                     uint32_t length) {
  for(uint32_t i = 0; i < length; i++) g_slot_bytes[offset + i] &= bytes[i];
}

static int32_t slot_program(void* ctx, uint32_t offset, const void* data,
                            uint32_t length) {
  const uint8_t* bytes = data;
  (void)ctx;
  if(is_inside_slot(offset, length) == false ||
     offset % SLOT_PAGE_BYTES != 0 ||
     length % SLOT_PAGE_BYTES != 0) {
    return -1;
  }
  program_like_flash_by_clearing_bits_only(offset, bytes, length);
  return 0;
}

static bool is_queue_busy(void* queue_context) {
  return sc_queue_has_job(queue_context);
}

static int read_public_key(const char* dir) {
  char path[PATH_MAX_BYTES];
  char text[PUBLIC_KEY_FILE_MAX + 1];
  snprintf(path, sizeof path, "%s/update.pub", dir);
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    fprintf(stderr, "ftwebd: no %s (tools/release/release.py writes it)\n",
            path);
    return -1;
  }
  size_t length = fread(text, 1, PUBLIC_KEY_FILE_MAX, file);
  fclose(file);
  while(length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r'))
    length--;
  bool is_good = length == PUBLIC_KEY_HEX_DIGITS;
  for(size_t i = 0; is_good && i < SC_UPDATE_PUBLIC_KEY_BYTES; i++) {
    unsigned int value_of_two_hex_digits;
    char pair[3] = {text[2 * i], text[2 * i + 1], 0};
    is_good = strspn(pair, "0123456789abcdef") == 2 &&
              sscanf(pair, "%2x", &value_of_two_hex_digits) == 1;
    g_public_key[i] = (uint8_t)value_of_two_hex_digits;
  }
  if(is_good == false || g_public_key[0] != 0x04) {
    fprintf(stderr, "ftwebd: %s is not a public key (130 hex digits)\n", path);
    return -1;
  }
  return 0;
}

typedef char manifest_read_limit_fits_uint32
  [MANIFEST_READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE <= UINT32_MAX ? 1 : -1];

static void check_channel_under_lock(void) {
  ft_err error;
  static char text[MANIFEST_READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE];
  char path[PATH_MAX_BYTES];
  if(sc_update_begin_check(&g_update, &error) != 0) return;
  g_last_check_ms = control_clock(NULL);
  const char* channel = sc_update_channel_name(g_update.channel);
  snprintf(path, sizeof path, "%s/%s.manifest", g_update_folder, channel);
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    char reason[96];
    snprintf(reason, sizeof reason, "no manifest for the %s channel", channel);
    sc_update_fail_check(&g_update, reason);
    return;
  }
  size_t length = fread(text, 1, sizeof text, file);
  fclose(file);
  sc_update_take_manifest(&g_update, text, (uint32_t)length);
}

static void restart_in_this_process_under_lock(void) {
  sc_update_channel channel = g_update.channel;
  snprintf(g_current_version, sizeof g_current_version, "%s",
           g_update.available.version);
  g_config.running_build = g_update.available.build;
  sc_update_init(&g_update, &g_config, channel);
  printf("ftwebd: update: restarted into %s build %lu (same process)\n",
         g_current_version, (unsigned long)g_config.running_build);
  fflush(stdout);
  check_channel_under_lock();
}

static void* download_verify_then_restart_when_idle(void* argument) {
  static uint8_t chunk[DOWNLOAD_CHUNK_BYTES_NOT_WHOLE_PAGES];
  (void)argument;
  FILE* file = fopen(g_image_path, "rb");
  if(file == NULL) {
    pthread_mutex_lock(&g_update_lock);
    sc_update_fail_download(&g_update, "the image is not on the server");
    pthread_mutex_unlock(&g_update_lock);
    return NULL;
  }
  bool is_going = true;
  while(is_going) {
    size_t length = fread(chunk, 1, sizeof chunk, file);
    if(length == 0) break;
    pthread_mutex_lock(&g_update_lock);
    is_going = sc_update_add(&g_update, chunk, (uint32_t)length) == 0;
    pthread_mutex_unlock(&g_update_lock);
    sleep_ms(DOWNLOAD_PAUSE_MS);
  }
  bool is_read_error = ferror(file) != 0;
  fclose(file);
  pthread_mutex_lock(&g_update_lock);
  if(is_going && is_read_error) {
    sc_update_fail_download(&g_update, "the image's download broke");
  } else if(is_going) {
    sc_update_finish(&g_update);
  }
  while(sc_update_verify_step(&g_update) == SC_UPDATE_VERIFYING) {
    pthread_mutex_unlock(&g_update_lock);
    sleep_ms(VERIFY_STEP_PAUSE_MS);
    pthread_mutex_lock(&g_update_lock);
  }
  bool is_ready = g_update.state == SC_UPDATE_READY;
  pthread_mutex_unlock(&g_update_lock);
  if(is_ready == false) return NULL;
  sleep_ms(READY_LASTS_BEFORE_RESTART_MS);
  for(;;) {
    pthread_mutex_lock(&g_update_lock);
    if(sc_update_may_restart(&g_update)) {
      restart_in_this_process_under_lock();
      pthread_mutex_unlock(&g_update_lock);
      return NULL;
    }
    pthread_mutex_unlock(&g_update_lock);
    sleep_ms(IDLE_GATE_POLL_MS);
  }
}

static void tell_page_update_changed(void* events) {
  sc_events_changed(events, SC_EVENTS_API_UPDATE);
}

int update_init(const char* update_folder_outliving_the_run,
                sc_queue* idle_gate_queue,
                sc_events* events_told_of_each_change) {
  if(read_public_key(update_folder_outliving_the_run) != 0) return -1;
  if(sc_update_psa_init(&g_psa) != 0) {
    fprintf(stderr, "ftwebd: update: PSA crypto does not start\n");
    return -1;
  }
  memset(g_slot_bytes, 0xFF, sizeof g_slot_bytes);
  g_slot.read = slot_read;
  g_slot.erase = slot_erase;
  g_slot.program = slot_program;
  g_slot.ctx = NULL;
  g_slot.sector_multiple_region_bytes = SLOT_BYTES;
  g_slot.sector_bytes = SLOT_SECTOR_BYTES;
  g_slot.page_bytes = SLOT_PAGE_BYTES;
  snprintf(g_current_version, sizeof g_current_version, "%s", SC_VERSION);
  g_config.running_version = g_current_version;
  g_config.running_build = SC_BUILD;
  g_config.compiled_in_public_key = g_public_key;
  g_config.sha256 = &g_psa.sha256;
  g_config.verify = sc_update_psa_verify;
  g_config.verify_context = NULL;
  g_config.slot = &g_slot;
  g_config.is_busy = is_queue_busy;
  g_config.busy_context = idle_gate_queue;
  g_config.on_status_changed_or_null = tell_page_update_changed;
  g_config.status_changed_context = events_told_of_each_change;
  pthread_mutex_lock(&g_update_lock);
  g_update_folder = update_folder_outliving_the_run;
  sc_update_init(&g_update, &g_config, SC_UPDATE_CHANNEL_RELEASE);
  check_channel_under_lock();
  g_is_on = true;
  const char* said = "up to date";
  if(g_update.has_available) said = g_update.available.version;
  if(g_update.state == SC_UPDATE_FAILED) said = g_update.error.message;
  printf("ftwebd: update: %s build %lu, from %s, release channel: %s\n",
         g_current_version, (unsigned long)g_config.running_build,
         update_folder_outliving_the_run, said);
  pthread_mutex_unlock(&g_update_lock);
  return 0;
}

bool update_is_on(void) {
  pthread_mutex_lock(&g_update_lock);
  bool is_on = g_is_on;
  pthread_mutex_unlock(&g_update_lock);
  return is_on;
}

void update_current_version(char* out, size_t capacity) {
  pthread_mutex_lock(&g_update_lock);
  snprintf(out, capacity, "%s", g_current_version);
  pthread_mutex_unlock(&g_update_lock);
}

static char* status_json_under_lock_for_the_caller_to_free(int32_t* length) {
  char* json = malloc(SC_UPDATE_STATUS_MAX);
  if(json == NULL) return NULL;
  *length = sc_update_write_status(&g_update, json, SC_UPDATE_STATUS_MAX);
  return json;
}

static void send_status_after_the_lock_is_given_back(sc_api_reply* reply,
                                                     int code, char* json,
                                                     int32_t length) {
  if(json == NULL || length < 0) {
    free(json);
    sc_api_reply_error(reply, 500, "out of memory");
    return;
  }
  sc_api_reply_memory(reply, code, "application/json", "no-store", json,
                      (size_t)length, free);
}

static void answer_status(sc_api_reply* reply) {
  int32_t length = -1;
  pthread_mutex_lock(&g_update_lock);
  uint32_t age_ms = control_clock(NULL) - g_last_check_ms;
  bool is_settled =
    g_update.state == SC_UPDATE_IDLE || g_update.state == SC_UPDATE_FAILED;
  if(is_settled && age_ms >= FAKE_RECHECK_ON_STATUS_READ_AFTER_MS) {
    check_channel_under_lock();
  }
  char* json = status_json_under_lock_for_the_caller_to_free(&length);
  pthread_mutex_unlock(&g_update_lock);
  send_status_after_the_lock_is_given_back(reply, 200, json, length);
}

static int set_image_path_from_the_url_file_name(const char* url) {
  const char* name = strrchr(url, '/');
  if(name == NULL) return -1;
  name++;
  size_t length = strlen(name);
  if(length == 0 || name[0] == '.') return -1;
  if(strspn(name,
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
            "0123456789._-") != length) {
    return -1;
  }
  int written =
    snprintf(g_image_path, sizeof g_image_path, "%s/%s", g_update_folder, name);
  return written > 0 && (size_t)written < sizeof g_image_path ? 0 : -1;
}

static void install(sc_api_reply* reply) {
  int32_t length = -1;
  pthread_mutex_lock(&g_update_lock);
  switch(sc_update_begin_install(&g_update)) {
    case SC_UPDATE_INSTALL_STARTED: {
      pthread_t thread;
      if(set_image_path_from_the_url_file_name(g_update.available.url) != 0) {
        sc_update_fail_download(&g_update, "the image's url names no file");
      } else if(pthread_create(&thread, NULL,
                               download_verify_then_restart_when_idle,
                               NULL) != 0) {
        sc_update_fail_download(&g_update, "the download did not start");
      } else {
        pthread_detach(thread);
      }
      char* json = status_json_under_lock_for_the_caller_to_free(&length);
      pthread_mutex_unlock(&g_update_lock);
      send_status_after_the_lock_is_given_back(reply, 202, json, length);
      return;
    }
    case SC_UPDATE_INSTALL_BUSY:
      pthread_mutex_unlock(&g_update_lock);
      sc_api_reply_error(
        reply, 409,
        "a task is queued, running or waiting: install when the "
        "scanner is idle");
      return;
    case SC_UPDATE_INSTALL_NONE:
      pthread_mutex_unlock(&g_update_lock);
      sc_api_reply_error(reply, 409, "no update available");
      return;
    case SC_UPDATE_INSTALL_NOT_IDLE:
      pthread_mutex_unlock(&g_update_lock);
      sc_api_reply_error(reply, 409, "the update is not idle");
      return;
    case SC_UPDATE_INSTALL_FAILED: {
      char reason[sizeof g_update.error.message];
      snprintf(reason, sizeof reason, "%s", g_update.error.message);
      pthread_mutex_unlock(&g_update_lock);
      sc_api_reply_error(reply, 500, reason);
      return;
    }
  }
  pthread_mutex_unlock(&g_update_lock);
}

static void change_channel(sc_api_reply* reply, const http_req* r) {
  char name[SC_BODY_CHANNEL_MAX], reason[SC_BODY_REASON_MAX];
  sc_update_channel channel;
  ft_err error;
  int32_t length = -1;
  if(sc_body_parse_channel(r->body ? r->body : "", r->body_length_bytes, name,
                           reason) != 0) {
    sc_api_reply_error(reply, 422, reason);
    return;
  }
  if(sc_update_channel_from_name(name, &channel) != 0) {
    sc_api_reply_error(reply, 422, "channel must be release or main");
    return;
  }
  pthread_mutex_lock(&g_update_lock);
  if(sc_update_set_channel(&g_update, channel, &error) != 0) {
    pthread_mutex_unlock(&g_update_lock);
    sc_api_reply_error(reply, 409, error.message);
    return;
  }
  check_channel_under_lock();
  char* json = status_json_under_lock_for_the_caller_to_free(&length);
  pthread_mutex_unlock(&g_update_lock);
  send_status_after_the_lock_is_given_back(reply, 200, json, length);
}

void update_route(sc_api_reply* reply, const http_req* r, int segment_count,
                  char** segments, bool is_get, bool is_post) {
  if(segment_count == 2 && is_get) {
    answer_status(reply);
    return;
  }
  if(segment_count == 3 && is_post && strcmp(segments[2], "install") == 0) {
    install(reply);
    return;
  }
  if(segment_count == 3 && is_post && strcmp(segments[2], "channel") == 0) {
    change_channel(reply, r);
    return;
  }
  sc_api_reply_error(reply, 404, "not found");
}
