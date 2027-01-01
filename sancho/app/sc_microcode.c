/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_microcode.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_microcode.h"
#include "sc_api_reply.h"
#include "sc_body.h"
#include "sc_events.h"
#include "sc_microcode_store.h"
#include "sc_queue.h"
#include "sc_record.h"
#include "sc_scanner.h"
#include "sc_thread.h"

#define LOG_LINE_BYTES 256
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
#define NOT_UPLOADED_REASON "not uploaded"
#define CANNOT_START_THE_UPLOAD_REASON "cannot start the upload"
#define OUT_OF_MEMORY_REASON "no microcode to upload: out of memory"
#define CANNOT_STORE_TEXT "cannot store the microcode"

typedef enum {
  STORED_IMAGE_LENT,
  STORED_IMAGE_NONE,
  STORED_IMAGE_NO_MEMORY_FOR_A_COPY
} stored_image_lookup;

typedef struct stored_identity {
  const ft_microcode_entry* entry_or_null_when_unverified;
  char sha256[FT_SHA256_HEX_BYTES];
} stored_identity;

typedef struct shared_under_lock_state {
  sc_lock lock;
  stored_identity stored;
  bool is_stored;
  bool is_storing;
  sc_scanner_seen scanner_seen_at_last_open;
  sc_scanner_upload last_upload;
  char last_upload_error[SC_SCANNER_REASON_BYTES];
} shared_under_lock_state;

static struct {
  const sc_microcode_config* config;
  uint8_t* lent_copy_or_null;
  shared_under_lock_state shared;
} g_microcode;

static void log_line(const char* format, ...) {
  const sc_platform* platform = g_microcode.config->platform;
  char line[LOG_LINE_BYTES];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(line, sizeof line, format, arguments);
  va_end(arguments);
  platform->log(platform->context, line);
}

static ft_microcode_match check_against_the_known_list(const uint8_t* image,
                                                       size_t length_bytes) {
  const sc_microcode_config* config = g_microcode.config;
  return ft_check_microcode(image, length_bytes, config->known,
                            config->known_count);
}

static stored_identity identity_of(const ft_microcode_match* match,
                                   sc_microcode_loaded loaded) {
  stored_identity identity;
  identity.entry_or_null_when_unverified =
    loaded == SC_MICROCODE_LOADED ? match->entry : NULL;
  memcpy(identity.sha256, match->sha256, sizeof identity.sha256);
  return identity;
}

static bool is_usable(sc_microcode_loaded loaded) {
  return loaded == SC_MICROCODE_LOADED ||
         loaded == SC_MICROCODE_LOADED_UNVERIFIED;
}

static const uint8_t* find_checked_mapped_image_or_null(
  stored_identity* identity_out) {
  const sc_microcode_config* config = g_microcode.config;
  sc_record record = {config->data, SC_MICROCODE_STORE_OFFSET,
                      SC_MICROCODE_STORE_COPY_BYTES};
  uint32_t payload_offset = 0;
  uint32_t payload_bytes = 0;
  if(sc_record_locate(&record, &payload_offset, &payload_bytes) !=
     SC_RECORD_FOUND)
    return NULL;
  const uint8_t* payload = config->data_mapped_or_null + payload_offset;
  ft_microcode_match match;
  sc_microcode_loaded loaded = sc_microcode_store_judge(
    payload, payload_bytes, config->known, config->known_count, &match);
  if(is_usable(loaded) == false) return NULL;
  *identity_out = identity_of(&match, loaded);
  return payload;
}

static stored_image_lookup lend_a_checked_copy(const uint8_t** image_out,
                                               stored_identity* identity_out) {
  const sc_microcode_config* config = g_microcode.config;
  uint8_t* copy = malloc(SC_MICROCODE_STORE_PAYLOAD_MAX);
  if(copy == NULL) return STORED_IMAGE_NO_MEMORY_FOR_A_COPY;
  ft_microcode_match match;
  sc_microcode_loaded loaded = sc_microcode_store_load(
    config->data, copy, config->known, config->known_count, &match);
  if(is_usable(loaded) == false) {
    free(copy);
    return STORED_IMAGE_NONE;
  }
  g_microcode.lent_copy_or_null = copy;
  *image_out = copy;
  *identity_out = identity_of(&match, loaded);
  return STORED_IMAGE_LENT;
}

static stored_image_lookup lend_the_checked_stored_image(
  const uint8_t** image_out, stored_identity* identity_out) {
  *image_out = NULL;
  if(g_microcode.config->data_mapped_or_null == NULL)
    return lend_a_checked_copy(image_out, identity_out);
  *image_out = find_checked_mapped_image_or_null(identity_out);
  return *image_out != NULL ? STORED_IMAGE_LENT : STORED_IMAGE_NONE;
}

static void give_back_the_lent_image(void) {
  free(g_microcode.lent_copy_or_null);
  g_microcode.lent_copy_or_null = NULL;
}

static void tell_the_page_the_microcode_changed(void) {
  sc_events_changed(g_microcode.config->events, SC_EVENTS_SETUP_MICROCODE);
}

static void set_upload_with_the_lock_held(sc_scanner_upload upload,
                                          const char* error_when_failed) {
  shared_under_lock_state* shared = &g_microcode.shared;
  shared->last_upload = upload;
  shared->last_upload_error[0] = '\0';
  if(upload == SC_SCANNER_UPLOAD_FAILED && error_when_failed != NULL) {
    snprintf(shared->last_upload_error, sizeof shared->last_upload_error, "%s",
             error_when_failed);
  }
}

static void note_seen(void* context, sc_scanner_seen seen_at_open) {
  (void)context;
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  bool is_new = shared->scanner_seen_at_last_open != seen_at_open;
  shared->scanner_seen_at_last_open = seen_at_open;
  sc_lock_give(&shared->lock);
  if(is_new) tell_the_page_the_microcode_changed();
}

static void note_upload(void* context, sc_scanner_upload upload,
                        const char* error_when_failed_or_null) {
  (void)context;
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  set_upload_with_the_lock_held(upload, error_when_failed_or_null);
  sc_lock_give(&shared->lock);
  tell_the_page_the_microcode_changed();
}

static const uint8_t* borrow_the_stored_image_or_null(
  void* context, char reason[SC_SCANNER_REASON_BYTES]) {
  (void)context;
  const uint8_t* image = NULL;
  stored_identity identity;
  switch(lend_the_checked_stored_image(&image, &identity)) {
    case STORED_IMAGE_LENT:
      if(identity.entry_or_null_when_unverified == NULL) {
        log_line("uploading unverified microcode, sha256 %s", identity.sha256);
      }
      return image;
    case STORED_IMAGE_NONE:
      return NULL;
    case STORED_IMAGE_NO_MEMORY_FOR_A_COPY:
      snprintf(reason, SC_SCANNER_REASON_BYTES, "%s", OUT_OF_MEMORY_REASON);
      return NULL;
  }
  return NULL;
}

static void give_back_the_stored_image(void* context, const uint8_t* image) {
  (void)context;
  (void)image;
  give_back_the_lent_image();
}

void sc_microcode_init(const sc_microcode_config* config_outliving_the_run) {
  memset(&g_microcode, 0, sizeof g_microcode);
  g_microcode.config = config_outliving_the_run;
  sc_lock_init(&g_microcode.shared.lock, "microcode state", SC_LOCK_HELD_ALONE);
  const uint8_t* image = NULL;
  stored_identity identity;
  stored_image_lookup lookup = lend_the_checked_stored_image(&image, &identity);
  give_back_the_lent_image();
  if(lookup != STORED_IMAGE_LENT) {
    log_line("no microcode stored");
    return;
  }
  sc_lock_take(&g_microcode.shared.lock);
  g_microcode.shared.stored = identity;
  g_microcode.shared.is_stored = true;
  sc_lock_give(&g_microcode.shared.lock);
  if(identity.entry_or_null_when_unverified == NULL) {
    log_line("microcode stored: unverified (sha256 %s)", identity.sha256);
  } else {
    log_line("microcode stored: %s",
             identity.entry_or_null_when_unverified->version);
  }
}

sc_scanner_image sc_microcode_image(void) {
  sc_scanner_image image = {NULL, borrow_the_stored_image_or_null,
                            give_back_the_stored_image};
  return image;
}

sc_scanner_watcher sc_microcode_watcher(void) {
  sc_scanner_watcher watcher = {NULL, note_seen, note_upload};
  return watcher;
}

static void write_stored_object_json(const stored_identity* identity, char* out,
                                     size_t capacity) {
  const ft_microcode_entry* entry = identity->entry_or_null_when_unverified;
  if(entry == NULL) {
    snprintf(out, capacity,
             "{\"sha256\":\"%s\",\"version\":\"unverified\",\"models\":\"\","
             "\"verified\":false}",
             identity->sha256);
    return;
  }
  char version[FIELD_JSON_CAPACITY_BYTES];
  char models[FIELD_JSON_CAPACITY_BYTES];
  sc_body_write_string(entry->version, version, sizeof version);
  sc_body_write_string(entry->models_tested_on, models, sizeof models);
  snprintf(out, capacity, "{\"sha256\":\"%s\",\"version\":%s,\"models\":%s}",
           entry->file_sha256_lower_hex, version, models);
}

void sc_microcode_get(sc_api_reply* reply) {
  static const char* SCANNERS[] = {"none", "loader", "microcode"};
  static const char* STATES[] = {"idle", "uploading", "failed"};
  shared_under_lock_state* shared = &g_microcode.shared;
  char stored[STORED_JSON_CAPACITY_BYTES];
  char error[JSON_ESCAPED_CAPACITY_BYTES(SC_SCANNER_REASON_BYTES)];
  sc_lock_take(&shared->lock);
  if(shared->is_stored) {
    write_stored_object_json(&shared->stored, stored, sizeof stored);
  } else {
    snprintf(stored, sizeof stored, "null");
  }
  if(shared->last_upload == SC_SCANNER_UPLOAD_FAILED) {
    sc_body_write_string(shared->last_upload_error, error, sizeof error);
  } else {
    snprintf(error, sizeof error, "null");
  }
  sc_scanner_seen scanner = shared->scanner_seen_at_last_open;
  sc_scanner_upload upload = shared->last_upload;
  sc_lock_give(&shared->lock);
  sc_api_reply_json(reply, 200,
                    "{\"scanner\":\"%s\",\"stored\":%s,\"state\":\"%s\","
                    "\"error\":%s}",
                    SCANNERS[scanner], stored, STATES[upload], error);
}

static void end_the_upload_then_tell_the_page(int32_t answer,
                                              const char* reason) {
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  if(answer == 0) {
    set_upload_with_the_lock_held(SC_SCANNER_UPLOAD_IDLE, NULL);
  } else {
    set_upload_with_the_lock_held(
      SC_SCANNER_UPLOAD_FAILED,
      reason[0] != '\0' ? reason : NOT_UPLOADED_REASON);
  }
  sc_lock_give(&shared->lock);
  tell_the_page_the_microcode_changed();
}

static void bring_up_then_tell_the_page(void* context) {
  (void)context;
  char reason[SC_SCANNER_REASON_BYTES] = "";
  int32_t answer = sc_scanner_bring_up(reason);
  end_the_upload_then_tell_the_page(answer, reason);
}

static void send_the_stored_one_then_tell_the_page(void* context) {
  (void)context;
  char reason[SC_SCANNER_REASON_BYTES] = "";
  int32_t answer = sc_scanner_send_the_stored_microcode(reason);
  end_the_upload_then_tell_the_page(answer, reason);
}

static bool save_the_checked_image(const uint8_t* checked_image,
                                   bool is_unverified_accepted) {
  const sc_microcode_config* config = g_microcode.config;
  ft_microcode_match rechecked_by_the_store;
  return sc_microcode_store_save(config->data, checked_image,
                                 FT_MICROCODE_BYTES, config->known,
                                 config->known_count, is_unverified_accepted,
                                 &rechecked_by_the_store) == SC_MICROCODE_SAVED;
}

static void stop_storing(void) {
  sc_lock_take(&g_microcode.shared.lock);
  g_microcode.shared.is_storing = false;
  sc_lock_give(&g_microcode.shared.lock);
}

static void reply_wrong_size(sc_api_reply* reply, uint64_t length_bytes) {
  sc_api_reply_json(reply, 400, "{\"error\":\"size\",\"size\":%lu}",
                    (unsigned long)length_bytes);
}

static void add_to_the_upload(void* upload, const char* bytes, size_t length) {
  sc_microcode_store_save_add(upload, (const uint8_t*)bytes, (uint32_t)length);
}

static void abandon_the_upload(void* upload) {
  sc_microcode_store_save_abort(upload);
  free(upload);
  stop_storing();
  log_line("microcode upload cut off: the stored microcode stays");
}

static void keep_the_stored_upload(sc_api_reply* reply,
                                   const ft_microcode_match* match) {
  bool is_unverified = match->result == FT_MICROCODE_UNKNOWN;
  stored_identity identity =
    identity_of(match, is_unverified ? SC_MICROCODE_LOADED_UNVERIFIED
                                     : SC_MICROCODE_LOADED);
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  shared->stored = identity;
  shared->is_stored = true;
  bool is_upload_asked =
    shared->scanner_seen_at_last_open != SC_SCANNER_SEEN_RUNNING;
  if(is_upload_asked) {
    set_upload_with_the_lock_held(SC_SCANNER_UPLOAD_RUNNING, NULL);
  }
  shared->is_storing = false;
  sc_lock_give(&shared->lock);
  tell_the_page_the_microcode_changed();
  if(is_unverified) {
    log_line(
      "microcode stored, unverified (sha256 %s): the user accepted the "
      "risk",
      match->sha256);
  } else {
    log_line("microcode stored, %s", match->entry->version);
  }
  if(is_upload_asked &&
     sc_queue_post_call(g_microcode.config->queue, bring_up_then_tell_the_page,
                        NULL) == false) {
    note_upload(NULL, SC_SCANNER_UPLOAD_FAILED, CANNOT_START_THE_UPLOAD_REASON);
  }
  char stored[STORED_JSON_CAPACITY_BYTES];
  write_stored_object_json(&identity, stored, sizeof stored);
  sc_api_reply_json(reply, 202, "{\"stored\":%s,\"uploading\":%s}", stored,
                    is_upload_asked ? "true" : "false");
}

static void finish_the_upload(void* upload, const sc_conn_request* request,
                              sc_api_reply* reply) {
  (void)request;
  ft_microcode_match match;
  sc_microcode_store_writer* writer = upload;
  sc_microcode_saved saved = sc_microcode_store_save_finish(writer, &match);
  uint32_t received_bytes = writer->received_bytes;
  free(writer);
  switch(saved) {
    case SC_MICROCODE_SAVED:
      keep_the_stored_upload(reply, &match);
      return;
    case SC_MICROCODE_SAVE_REFUSED:
      stop_storing();
      if(match.result == FT_MICROCODE_WRONG_SIZE) {
        reply_wrong_size(reply, received_bytes);
        return;
      }
      sc_api_reply_json(reply, 422,
                        "{\"error\":\"unknown\",\"sha256\":\"%s\","
                        "\"phrase\":\"%s\"}",
                        match.sha256, FT_MICROCODE_UNVERIFIED_PHRASE);
      return;
    case SC_MICROCODE_SAVE_FAILED:
      stop_storing();
      log_line(CANNOT_STORE_TEXT);
      sc_api_reply_error(reply, 500, CANNOT_STORE_TEXT);
      return;
  }
}

static const char* say_why_busy_with_the_lock_held_or_null(bool has_job) {
  const shared_under_lock_state* shared = &g_microcode.shared;
  if(has_job) return "busy: a task is queued or running";
  if(shared->last_upload == SC_SCANNER_UPLOAD_RUNNING)
    return "busy: the microcode is being sent to the scanner";
  if(shared->is_storing)
    return "busy: another microcode upload is being stored";
  return NULL;
}

static const char* start_storing_or_say_why_busy(bool has_job) {
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  const char* busy = say_why_busy_with_the_lock_held_or_null(has_job);
  if(busy == NULL) shared->is_storing = true;
  sc_lock_give(&shared->lock);
  return busy;
}

static const char* start_sending_or_say_why_not(bool has_job) {
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  const char* why_not = say_why_busy_with_the_lock_held_or_null(has_job);
  if(why_not == NULL && shared->is_stored == false)
    why_not = "no microcode is stored";
  if(why_not == NULL &&
     shared->scanner_seen_at_last_open != SC_SCANNER_SEEN_RUNNING)
    why_not = "the scanner does not run its microcode";
  if(why_not == NULL)
    set_upload_with_the_lock_held(SC_SCANNER_UPLOAD_RUNNING, NULL);
  sc_lock_give(&shared->lock);
  return why_not;
}

void sc_microcode_send(sc_api_reply* reply, bool has_job_read_before_the_call) {
  const char* why_not =
    start_sending_or_say_why_not(has_job_read_before_the_call);
  if(why_not != NULL) {
    sc_api_reply_error(reply, 409, why_not);
    return;
  }
  tell_the_page_the_microcode_changed();
  if(sc_queue_post_call(g_microcode.config->queue,
                        send_the_stored_one_then_tell_the_page,
                        NULL) == false) {
    note_upload(NULL, SC_SCANNER_UPLOAD_FAILED, CANNOT_START_THE_UPLOAD_REASON);
  }
  sc_api_reply_json(reply, 202, "{\"uploading\":true}");
}

sc_conn_body_destination sc_microcode_upload_destination(
  sc_api_reply* refusal, uint64_t declared_length_bytes,
  bool has_job_read_before_the_call, const char* unverified_phrase_or_empty) {
  if(declared_length_bytes > FT_MICROCODE_BYTES)
    return sc_conn_refuse_the_body(refusal, 413, SC_HTTP_BAD_REQUEST_MESSAGE);
  if(declared_length_bytes < FT_MICROCODE_BYTES) {
    reply_wrong_size(refusal, declared_length_bytes);
    return sc_conn_body_refused_as_replied();
  }
  const char* busy =
    start_storing_or_say_why_busy(has_job_read_before_the_call);
  if(busy != NULL) return sc_conn_refuse_the_body(refusal, 409, busy);
  const sc_microcode_config* config = g_microcode.config;
  bool is_unverified_accepted =
    strcmp(unverified_phrase_or_empty, FT_MICROCODE_UNVERIFIED_PHRASE) == 0;
  sc_microcode_store_writer* upload = malloc(sizeof *upload);
  if(upload == NULL || sc_microcode_store_save_start(
                         upload, config->data, config->known,
                         config->known_count, is_unverified_accepted) != 0) {
    free(upload);
    stop_storing();
    log_line(CANNOT_STORE_TEXT);
    return sc_conn_refuse_the_body(refusal, 500, CANNOT_STORE_TEXT);
  }
  sc_conn_body_writer writer = {add_to_the_upload, finish_the_upload,
                                abandon_the_upload, upload};
  return sc_conn_body_to(&writer);
}

static bool start_storing_if_none_stored(void) {
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  bool is_free = shared->is_stored == false && shared->is_storing == false;
  if(is_free) shared->is_storing = true;
  sc_lock_give(&shared->lock);
  return is_free;
}

bool sc_microcode_is_stored(void) {
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  bool is_stored = shared->is_stored;
  sc_lock_give(&shared->lock);
  return is_stored;
}

int32_t sc_microcode_import_if_none_stored(
  const uint8_t* image, size_t length_bytes,
  char reason_when_not_imported[SC_MICROCODE_REASON_BYTES]) {
  reason_when_not_imported[0] = '\0';
  if(start_storing_if_none_stored() == false) {
    snprintf(reason_when_not_imported, SC_MICROCODE_REASON_BYTES,
             "a microcode is stored already");
    return -1;
  }
  ft_microcode_match match = check_against_the_known_list(image, length_bytes);
  switch(match.result) {
    case FT_MICROCODE_OK:
      break;
    case FT_MICROCODE_WRONG_SIZE:
      stop_storing();
      snprintf(reason_when_not_imported, SC_MICROCODE_REASON_BYTES,
               "not %d bytes", FT_MICROCODE_BYTES);
      return -1;
    case FT_MICROCODE_UNKNOWN:
      stop_storing();
      snprintf(reason_when_not_imported, SC_MICROCODE_REASON_BYTES,
               "sha256 %s is not on the known list", match.sha256);
      return -1;
  }
  if(save_the_checked_image(image, false) == false) {
    stop_storing();
    snprintf(reason_when_not_imported, SC_MICROCODE_REASON_BYTES, "%s",
             CANNOT_STORE_TEXT);
    return -1;
  }
  shared_under_lock_state* shared = &g_microcode.shared;
  sc_lock_take(&shared->lock);
  shared->stored = identity_of(&match, SC_MICROCODE_LOADED);
  shared->is_stored = true;
  shared->is_storing = false;
  sc_lock_give(&shared->lock);
  tell_the_page_the_microcode_changed();
  return 0;
}
