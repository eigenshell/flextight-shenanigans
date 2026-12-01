/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_microcode.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_microcode.h"
#include "sc_microcode_page.h"
#include "sc_microcode_store.h"
#include "sc_setup.h"

#define JSON_TYPE "application/json"
#define HTML_TYPE "text/html; charset=utf-8"
#define UPLOAD_PATH "/setup/microcode"
#define UINT32_DECIMAL_DIGITS_MAX 10
#define NO_SCANNER_ERROR                                          \
  "no scanner answered: switch it on; Sancho uploads the stored " \
  "microcode when its loader answers"

typedef enum route { ROUTE_PAGE, ROUTE_MICROCODE, ROUTE_UNKNOWN } route;

typedef enum request_method {
  METHOD_GET,
  METHOD_POST,
  METHOD_OTHER
} request_method;

typedef struct writer {
  uint8_t* buffer;
  uint32_t capacity;
  uint32_t length;
  bool is_full;
} writer;

static writer start_writer(uint8_t* buffer, uint32_t capacity) {
  writer w = {buffer, capacity, 0, false};
  return w;
}

static void put_character(writer* w, char character) {
  if(w->length >= w->capacity) {
    w->is_full = true;
    return;
  }
  w->buffer[w->length] = character;
  w->length++;
}

static void put_text(writer* w, const char* text) {
  for(const char* at = text; *at != 0; at++) put_character(w, *at);
}

static void put_json_string(writer* w, const char* text) {
  put_character(w, '"');
  for(const char* at = text; *at != 0; at++) {
    uint8_t byte = *at;
    if(byte == '"' || byte == '\\') {
      put_character(w, '\\');
      put_character(w, *at);
    } else if(byte < 0x20 || byte > 0x7e) {
      put_character(w, '?');
    } else {
      put_character(w, *at);
    }
  }
  put_character(w, '"');
}

static void put_number(writer* w, uint32_t value) {
  char digits_lowest_first[UINT32_DECIMAL_DIGITS_MAX];
  uint32_t count = 0;
  do {
    digits_lowest_first[count] = (char)('0' + value % 10);
    count++;
    value = value / 10;
  } while(value > 0);
  while(count > 0) {
    count--;
    put_character(w, digits_lowest_first[count]);
  }
}

static void put_entry(writer* w, const ft_microcode_entry* entry) {
  put_text(w, "{\"sha256\":");
  put_json_string(w, entry->file_sha256_lower_hex);
  put_text(w, ",\"version\":");
  put_json_string(w, entry->version);
  put_text(w, ",\"models\":");
  put_json_string(w, entry->models_tested_on);
  put_character(w, '}');
}

static void clear_reply(sc_setup_reply* reply) {
  memset(reply, 0, sizeof *reply);
}

static void reply_error(sc_microcode* microcode, sc_setup_reply* reply,
                        uint16_t status, const char* message);

static void reply_json_or_500_if_full(sc_microcode* microcode,
                                      sc_setup_reply* reply, uint16_t status,
                                      const writer* w) {
  if(w->is_full) {
    reply_error(microcode, reply, 500, "reply too long");
    return;
  }
  clear_reply(reply);
  reply->status = status;
  reply->content_type = JSON_TYPE;
  reply->body = microcode->last_reply_json;
  reply->body_length = w->length;
}

static void reply_error(sc_microcode* microcode, sc_setup_reply* reply,
                        uint16_t status, const char* message) {
  writer w =
    start_writer(microcode->last_reply_json, sizeof microcode->last_reply_json);
  put_text(&w, "{\"error\":");
  put_json_string(&w, message);
  put_character(&w, '}');
  if(w.is_full) {
    w.length = 0;
    w.is_full = false;
    put_text(&w, "{\"error\":\"reply too long\"}");
  }
  reply_json_or_500_if_full(microcode, reply, status, &w);
}

static void reply_page(sc_setup_reply* reply) {
  clear_reply(reply);
  reply->status = 200;
  reply->content_type = HTML_TYPE;
  reply->body = sc_microcode_page_gzip;
  reply->body_length = sc_microcode_page_gzip_bytes;
  reply->content_encoding = "gzip";
}

static void reply_size(sc_microcode* microcode, sc_setup_reply* reply,
                       uint32_t size) {
  writer w =
    start_writer(microcode->last_reply_json, sizeof microcode->last_reply_json);
  put_text(&w, "{\"error\":\"size\",\"size\":");
  put_number(&w, size);
  put_character(&w, '}');
  reply_json_or_500_if_full(microcode, reply, 400, &w);
}

static void reply_unknown(sc_microcode* microcode, sc_setup_reply* reply,
                          const char* sha256) {
  writer w =
    start_writer(microcode->last_reply_json, sizeof microcode->last_reply_json);
  put_text(&w, "{\"error\":\"unknown\",\"sha256\":");
  put_json_string(&w, sha256);
  put_character(&w, '}');
  reply_json_or_500_if_full(microcode, reply, 422, &w);
}

static bool is_path_with_optional_query(const char* path, const char* name) {
  size_t length = strlen(name);
  if(strncmp(path, name, length) != 0) return false;
  return path[length] == 0 || path[length] == '?';
}

static route classify_route(const char* path) {
  if(path == NULL) return ROUTE_UNKNOWN;
  if(is_path_with_optional_query(path, "/")) return ROUTE_PAGE;
  if(is_path_with_optional_query(path, UPLOAD_PATH)) return ROUTE_MICROCODE;
  return ROUTE_UNKNOWN;
}

static request_method classify_method(const char* name) {
  if(name == NULL) return METHOD_OTHER;
  if(strcmp(name, "GET") == 0) return METHOD_GET;
  if(strcmp(name, "POST") == 0) return METHOD_POST;
  return METHOD_OTHER;
}

static void set_upload(sc_microcode* microcode, sc_microcode_upload state,
                       const char* error) {
  microcode->last_upload = state;
  microcode->last_upload_error[0] = 0;
  if(state != SC_MICROCODE_FAILED || error == NULL) return;
  size_t length = strlen(error);
  if(length >= sizeof microcode->last_upload_error)
    length = sizeof microcode->last_upload_error - 1;
  memcpy(microcode->last_upload_error, error, length);
  microcode->last_upload_error[length] = 0;
}

static void answer_status(sc_microcode* microcode, sc_setup_reply* reply) {
  static const char* const SCANNERS[] = {"none", "loader", "microcode"};
  static const char* const STATES[] = {"idle", "uploading", "failed"};
  writer w =
    start_writer(microcode->last_reply_json, sizeof microcode->last_reply_json);
  put_text(&w, "{\"scanner\":");
  put_json_string(&w, SCANNERS[microcode->scanner_at_last_probe]);
  put_text(&w, ",\"stored\":");
  if(microcode->is_stored) {
    put_entry(&w, microcode->stored_entry);
  } else {
    put_text(&w, "null");
  }
  put_text(&w, ",\"state\":");
  put_json_string(&w, STATES[microcode->last_upload]);
  put_text(&w, ",\"error\":");
  if(microcode->last_upload == SC_MICROCODE_FAILED) {
    put_json_string(&w, microcode->last_upload_error);
  } else {
    put_text(&w, "null");
  }
  put_character(&w, '}');
  reply_json_or_500_if_full(microcode, reply, 200, &w);
}

static void answer_upload(sc_microcode* microcode, const uint8_t* body,
                          uint32_t body_length, sc_setup_reply* reply) {
  ft_microcode_match match;
  sc_microcode_saved saved =
    sc_microcode_store_save(microcode->flash, body, body_length,
                            microcode->known, microcode->known_count, &match);
  switch(saved) {
    case SC_MICROCODE_SAVED:
      break;
    case SC_MICROCODE_SAVE_REFUSED:
      if(match.result == FT_MICROCODE_WRONG_SIZE) {
        reply_size(microcode, reply, body_length);
      } else {
        reply_unknown(microcode, reply, match.sha256);
      }
      return;
    case SC_MICROCODE_SAVE_FAILED:
      reply_error(microcode, reply, 500, "cannot store the microcode");
      return;
  }

  microcode->is_stored = true;
  microcode->stored_entry = match.entry;
  microcode->failed_uploads_to_this_loader = 0;
  microcode->is_next_probe_at_once = true;
  bool is_uploading =
    microcode->scanner_at_last_probe == SC_MICROCODE_SCANNER_LOADER;
  if(is_uploading) {
    set_upload(microcode, SC_MICROCODE_UPLOADING, NULL);
  } else {
    set_upload(microcode, SC_MICROCODE_IDLE, NULL);
  }
  writer w =
    start_writer(microcode->last_reply_json, sizeof microcode->last_reply_json);
  put_text(&w, "{\"stored\":");
  put_entry(&w, match.entry);
  put_text(&w, ",\"uploading\":");
  put_text(&w, is_uploading ? "true" : "false");
  put_character(&w, '}');
  reply_json_or_500_if_full(microcode, reply, 202, &w);
}

sc_microcode_loaded sc_microcode_init(
  sc_microcode* microcode, const sc_flash* flash_that_outlives_microcode,
  const ft_microcode_entry* known_that_outlives_microcode, uint32_t known_count,
  uint8_t scratch_image_out[FT_MICROCODE_BYTES],
  ft_microcode_match* match_out) {
  memset(microcode, 0, sizeof *microcode);
  microcode->flash = flash_that_outlives_microcode;
  microcode->known = known_that_outlives_microcode;
  microcode->known_count = known_count;
  microcode->scanner_at_last_probe = SC_MICROCODE_SCANNER_NONE;
  microcode->last_upload = SC_MICROCODE_IDLE;
  sc_microcode_loaded loaded = sc_microcode_store_load(
    flash_that_outlives_microcode, scratch_image_out,
    known_that_outlives_microcode, known_count, match_out);
  if(loaded == SC_MICROCODE_LOADED) {
    microcode->is_stored = true;
    microcode->stored_entry = match_out->entry;
  }
  return loaded;
}

void sc_microcode_handle(sc_microcode* microcode, const char* method,
                         const char* path, const uint8_t* body,
                         uint32_t body_length, uint32_t now_ms,
                         sc_setup_reply* reply) {
  /* the clock is the cadence's; a request needs none today */
  (void)now_ms;
  request_method kind = classify_method(method);
  switch(classify_route(path)) {
    case ROUTE_PAGE:
      if(kind == METHOD_GET) {
        reply_page(reply);
        return;
      }
      break;
    case ROUTE_MICROCODE:
      if(kind == METHOD_GET) {
        answer_status(microcode, reply);
        return;
      }
      if(kind == METHOD_POST) {
        answer_upload(microcode, body, body_length, reply);
        return;
      }
      break;
    case ROUTE_UNKNOWN:
      reply_error(microcode, reply, 404, "not found");
      return;
  }
  reply_error(microcode, reply, 405, "method not allowed");
}

bool sc_microcode_takes_body(const char* method, const char* path) {
  return classify_method(method) == METHOD_POST &&
         classify_route(path) == ROUTE_MICROCODE;
}

bool sc_microcode_refuse_size(sc_microcode* microcode, uint32_t content_length,
                              sc_setup_reply* reply) {
  if(content_length == FT_MICROCODE_BYTES) return false;
  reply_size(microcode, reply, content_length);
  return true;
}

void sc_microcode_refuse_busy(sc_microcode* microcode,
                              const char* platform_busy_reason,
                              sc_setup_reply* reply) {
  reply_error(microcode, reply, 409, platform_busy_reason);
}

bool sc_microcode_is_probe_due(const sc_microcode* microcode, uint32_t now_ms) {
  if(microcode->has_probed == false || microcode->is_next_probe_at_once)
    return true;
  return now_ms - microcode->last_probe_end_ms >= SC_MICROCODE_PROBE_MS;
}

void sc_microcode_ask_probe(sc_microcode* microcode) {
  microcode->is_next_probe_at_once = true;
}

void sc_microcode_note_scanner(sc_microcode* microcode,
                               sc_microcode_scanner seen,
                               uint32_t probe_end_ms) {
  microcode->scanner_at_last_probe = seen;
  microcode->has_probed = true;
  microcode->last_probe_end_ms = probe_end_ms;
  microcode->is_next_probe_at_once = false;
  if(seen == SC_MICROCODE_SCANNER_LOADER) return;
  microcode->failed_uploads_to_this_loader = 0;
  if(microcode->last_upload != SC_MICROCODE_UPLOADING) return;
  switch(seen) {
    case SC_MICROCODE_SCANNER_RUNNING:
      set_upload(microcode, SC_MICROCODE_IDLE, NULL);
      break;
    case SC_MICROCODE_SCANNER_NONE:
      set_upload(microcode, SC_MICROCODE_FAILED, NO_SCANNER_ERROR);
      break;
    case SC_MICROCODE_SCANNER_LOADER:
      break;
  }
}

bool sc_microcode_should_upload(const sc_microcode* microcode,
                                uint32_t now_ms) {
  if(microcode->scanner_at_last_probe != SC_MICROCODE_SCANNER_LOADER)
    return false;
  if(microcode->is_stored == false) return false;
  if(microcode->failed_uploads_to_this_loader >= SC_MICROCODE_ATTEMPTS)
    return false;
  if(microcode->failed_uploads_to_this_loader == 0) return true;
  return now_ms - microcode->last_failure_end_ms >= SC_MICROCODE_RETRY_MS;
}

void sc_microcode_note_upload(sc_microcode* microcode,
                              sc_microcode_upload state,
                              const char* error_or_null, uint32_t now_ms) {
  switch(state) {
    case SC_MICROCODE_UPLOADING:
      set_upload(microcode, SC_MICROCODE_UPLOADING, NULL);
      break;
    case SC_MICROCODE_IDLE:
      set_upload(microcode, SC_MICROCODE_IDLE, NULL);
      microcode->scanner_at_last_probe = SC_MICROCODE_SCANNER_RUNNING;
      microcode->failed_uploads_to_this_loader = 0;
      break;
    case SC_MICROCODE_FAILED:
      set_upload(
        microcode, SC_MICROCODE_FAILED,
        error_or_null != NULL ? error_or_null : "the microcode upload failed");
      microcode->failed_uploads_to_this_loader++;
      microcode->last_failure_end_ms = now_ms;
      break;
  }
}

sc_microcode_loaded sc_microcode_load(const sc_microcode* microcode,
                                      uint8_t image_out[FT_MICROCODE_BYTES],
                                      ft_microcode_match* match_out) {
  return sc_microcode_store_load(microcode->flash, image_out, microcode->known,
                                 microcode->known_count, match_out);
}

sc_microcode_scanner sc_microcode_get_scanner(const sc_microcode* microcode) {
  return microcode->scanner_at_last_probe;
}

sc_microcode_upload sc_microcode_get_upload(const sc_microcode* microcode) {
  return microcode->last_upload;
}

const ft_microcode_entry* sc_microcode_get_stored(
  const sc_microcode* microcode) {
  if(microcode->is_stored == false) return NULL;
  return microcode->stored_entry;
}
