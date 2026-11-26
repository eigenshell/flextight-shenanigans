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
/* the most decimal digits a uint32_t has */
#define DECIMAL_DIGITS_MAX 10
/* why an upload a POST asked for did not happen: nothing answered */
#define NO_SCANNER_ERROR                                          \
  "no scanner answered: switch it on; Sancho uploads the stored " \
  "microcode when its loader answers"

/* A request's path, sorted. */
typedef enum route {
  /* "/": the upload page */
  ROUTE_PAGE,
  /* "/setup/microcode" */
  ROUTE_MICROCODE,
  /* anything else */
  ROUTE_UNKNOWN
} route;

/* A request's method, sorted. */
typedef enum request_method {
  METHOD_GET,
  METHOD_POST,
  METHOD_OTHER
} request_method;

/* JSON being written into a buffer; once full, nothing more goes in. */
typedef struct writer {
  /* the next byte to write */
  char* at;
  /* one past the buffer's last byte */
  char* end;
  /* true once something did not fit */
  bool is_full;
} writer;

/* ---- JSON ------------------------------------------------------------ */

static writer start_writer(char* buffer, uint32_t capacity) {
  writer w = {buffer, buffer + capacity, false};
  return w;
}

static void put_character(writer* w, char character) {
  if(w->at >= w->end) {
    w->is_full = true;
    return;
  }
  *w->at = character;
  w->at++;
}

static void put_text(writer* w, const char* text) {
  for(const char* at = text; *at != 0; at++) put_character(w, *at);
}

/* text as a JSON string with its quotes: '"' and '\\' escaped; control
 * bytes and anything outside printable ASCII become '?' (an error text
 * can carry a device's INQUIRY bytes, which need not be UTF-8) */
static void put_string(writer* w, const char* text) {
  put_character(w, '"');
  for(const char* at = text; *at != 0; at++) {
    /* safe: the cast only reads the byte as 0..255 */
    uint8_t byte = (uint8_t)*at;
    if(byte == '"' || byte == '\\') {
      put_character(w, '\\');
      put_character(w, (char)byte);
    } else if(byte < 0x20 || byte > 0x7e) {
      put_character(w, '?');
    } else {
      put_character(w, (char)byte);
    }
  }
  put_character(w, '"');
}

static void put_number(writer* w, uint32_t value) {
  char digits[DECIMAL_DIGITS_MAX];
  uint32_t count = 0;
  /* the lowest digit first (value % 10), then the rest (value / 10) */
  do {
    digits[count] = (char)('0' + value % 10);
    count++;
    value = value / 10;
  } while(value > 0);
  while(count > 0) {
    count--;
    put_character(w, digits[count]);
  }
}

/* {"sha256":"..","version":"..","models":".."} */
static void put_entry(writer* w, const ft_microcode_entry* entry) {
  put_text(w, "{\"sha256\":");
  put_string(w, entry->sha256);
  put_text(w, ",\"version\":");
  put_string(w, entry->version);
  put_text(w, ",\"models\":");
  put_string(w, entry->models);
  put_character(w, '}');
}

/* ---- replies ---------------------------------------------------------- */

static void clear_reply(sc_setup_reply* reply) {
  memset(reply, 0, sizeof *reply);
}

/* {"error":"message"} */
static void reply_error(sc_microcode* microcode, sc_setup_reply* reply,
                        uint16_t status, const char* message);

/* reply as JSON: the writer's text in microcode's reply buffer (a
 * reply that did not fit becomes a 500) */
static void reply_json(sc_microcode* microcode, sc_setup_reply* reply,
                       uint16_t status, const writer* w) {
  if(w->is_full) {
    reply_error(microcode, reply, 500, "reply too long");
    return;
  }
  clear_reply(reply);
  reply->status = status;
  reply->content_type = JSON_TYPE;
  /* safe: char to uint8_t keeps the bytes as they are */
  reply->body = (const uint8_t*)microcode->reply_text;
  /* safe: at is never before the buffer's start */
  reply->body_length = (uint32_t)(w->at - microcode->reply_text);
}

static void reply_error(sc_microcode* microcode, sc_setup_reply* reply,
                        uint16_t status, const char* message) {
  writer w = start_writer(microcode->reply_text, sizeof microcode->reply_text);
  put_text(&w, "{\"error\":");
  put_string(&w, message);
  put_character(&w, '}');
  /* a message too long for the buffer: its start is enough */
  if(w.is_full) {
    w.at = microcode->reply_text;
    w.is_full = false;
    put_text(&w, "{\"error\":\"reply too long\"}");
  }
  reply_json(microcode, reply, status, &w);
}

static void reply_page(sc_setup_reply* reply) {
  clear_reply(reply);
  reply->status = 200;
  reply->content_type = HTML_TYPE;
  reply->body = sc_microcode_page;
  reply->body_length = sc_microcode_page_bytes;
  reply->content_encoding = "gzip";
}

/* {"error":"size","size":N} */
static void reply_size(sc_microcode* microcode, sc_setup_reply* reply,
                       uint32_t size) {
  writer w = start_writer(microcode->reply_text, sizeof microcode->reply_text);
  put_text(&w, "{\"error\":\"size\",\"size\":");
  put_number(&w, size);
  put_character(&w, '}');
  reply_json(microcode, reply, 400, &w);
}

/* {"error":"unknown","sha256":".."} */
static void reply_unknown(sc_microcode* microcode, sc_setup_reply* reply,
                          const char* sha256) {
  writer w = start_writer(microcode->reply_text, sizeof microcode->reply_text);
  put_text(&w, "{\"error\":\"unknown\",\"sha256\":");
  put_string(&w, sha256);
  put_character(&w, '}');
  reply_json(microcode, reply, 422, &w);
}

/* ---- requests --------------------------------------------------------- */

/* true when path is name, or name followed by a "?query" */
static bool is_path(const char* path, const char* name) {
  size_t length = strlen(name);
  if(strncmp(path, name, length) != 0) return false;
  return path[length] == 0 || path[length] == '?';
}

static route classify_route(const char* path) {
  if(path == NULL) return ROUTE_UNKNOWN;
  if(is_path(path, "/")) return ROUTE_PAGE;
  if(is_path(path, UPLOAD_PATH)) return ROUTE_MICROCODE;
  return ROUTE_UNKNOWN;
}

static request_method classify_method(const char* name) {
  if(name == NULL) return METHOD_OTHER;
  if(strcmp(name, "GET") == 0) return METHOD_GET;
  if(strcmp(name, "POST") == 0) return METHOD_POST;
  return METHOD_OTHER;
}

/* The upload's state and reason (error only kept for FAILED). */
static void set_upload(sc_microcode* microcode, sc_microcode_upload state,
                       const char* error) {
  microcode->upload = state;
  microcode->error[0] = 0;
  if(state != SC_MICROCODE_FAILED || error == NULL) return;
  size_t length = strlen(error);
  if(length >= sizeof microcode->error) length = sizeof microcode->error - 1;
  memcpy(microcode->error, error, length);
  microcode->error[length] = 0;
}

/* GET /setup/microcode */
static void answer_status(sc_microcode* microcode, sc_setup_reply* reply) {
  static const char* const SCANNERS[] = {"none", "loader", "microcode"};
  static const char* const STATES[] = {"idle", "uploading", "failed"};
  writer w = start_writer(microcode->reply_text, sizeof microcode->reply_text);
  put_text(&w, "{\"scanner\":");
  put_string(&w, SCANNERS[microcode->scanner]);
  put_text(&w, ",\"stored\":");
  if(microcode->is_stored) {
    put_entry(&w, microcode->stored);
  } else {
    put_text(&w, "null");
  }
  put_text(&w, ",\"state\":");
  put_string(&w, STATES[microcode->upload]);
  put_text(&w, ",\"error\":");
  if(microcode->upload == SC_MICROCODE_FAILED) {
    put_string(&w, microcode->error);
  } else {
    put_text(&w, "null");
  }
  put_character(&w, '}');
  reply_json(microcode, reply, 200, &w);
}

/* POST /setup/microcode: body is the file */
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
  microcode->stored = match.entry;
  /* a new image: the failures were the old one's, and the next probe
   * runs at once; the loader gets it there */
  microcode->failed_attempts = 0;
  microcode->is_probe_asked = true;
  bool is_uploading = microcode->scanner == SC_MICROCODE_SCANNER_LOADER;
  if(is_uploading) {
    set_upload(microcode, SC_MICROCODE_UPLOADING, NULL);
  } else {
    set_upload(microcode, SC_MICROCODE_IDLE, NULL);
  }
  writer w = start_writer(microcode->reply_text, sizeof microcode->reply_text);
  put_text(&w, "{\"stored\":");
  put_entry(&w, match.entry);
  put_text(&w, ",\"uploading\":");
  put_text(&w, is_uploading ? "true" : "false");
  put_character(&w, '}');
  reply_json(microcode, reply, 202, &w);
}

/* ---- public ----------------------------------------------------------- */

sc_microcode_loaded sc_microcode_init(sc_microcode* microcode,
                                      const sc_flash* flash,
                                      const ft_microcode_entry* known,
                                      uint32_t known_count,
                                      uint8_t image[FT_MICROCODE_BYTES],
                                      ft_microcode_match* match) {
  memset(microcode, 0, sizeof *microcode);
  microcode->flash = flash;
  microcode->known = known;
  microcode->known_count = known_count;
  microcode->scanner = SC_MICROCODE_SCANNER_NONE;
  microcode->upload = SC_MICROCODE_IDLE;
  sc_microcode_loaded loaded =
    sc_microcode_store_load(flash, image, known, known_count, match);
  if(loaded == SC_MICROCODE_LOADED) {
    microcode->is_stored = true;
    microcode->stored = match->entry;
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

void sc_microcode_refuse_busy(sc_microcode* microcode, const char* why,
                              sc_setup_reply* reply) {
  reply_error(microcode, reply, 409, why);
}

bool sc_microcode_is_probe_due(const sc_microcode* microcode, uint32_t now_ms) {
  if(microcode->is_probed == false || microcode->is_probe_asked) return true;
  /* unsigned subtraction: right across the clock's wrap */
  return now_ms - microcode->probed_ms >= SC_MICROCODE_PROBE_MS;
}

void sc_microcode_ask_probe(sc_microcode* microcode) {
  microcode->is_probe_asked = true;
}

void sc_microcode_note_scanner(sc_microcode* microcode,
                               sc_microcode_scanner seen, uint32_t now_ms) {
  microcode->scanner = seen;
  microcode->is_probed = true;
  microcode->probed_ms = now_ms;
  microcode->is_probe_asked = false;
  if(seen == SC_MICROCODE_SCANNER_LOADER) return;
  /* switched off, or its microcode runs: the next loader is a new
   * power-up, with every try left */
  microcode->failed_attempts = 0;
  if(microcode->upload != SC_MICROCODE_UPLOADING) return;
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
  if(microcode->scanner != SC_MICROCODE_SCANNER_LOADER) return false;
  if(microcode->is_stored == false) return false;
  if(microcode->failed_attempts >= SC_MICROCODE_ATTEMPTS) return false;
  if(microcode->failed_attempts == 0) return true;
  return now_ms - microcode->failed_ms >= SC_MICROCODE_RETRY_MS;
}

void sc_microcode_note_upload(sc_microcode* microcode,
                              sc_microcode_upload state, const char* error,
                              uint32_t now_ms) {
  switch(state) {
    case SC_MICROCODE_UPLOADING:
      set_upload(microcode, SC_MICROCODE_UPLOADING, NULL);
      break;
    case SC_MICROCODE_IDLE:
      set_upload(microcode, SC_MICROCODE_IDLE, NULL);
      microcode->scanner = SC_MICROCODE_SCANNER_RUNNING;
      microcode->failed_attempts = 0;
      break;
    case SC_MICROCODE_FAILED:
      set_upload(microcode, SC_MICROCODE_FAILED,
                 error != NULL ? error : "the microcode upload failed");
      microcode->failed_attempts++;
      microcode->failed_ms = now_ms;
      break;
  }
}

sc_microcode_loaded sc_microcode_load(const sc_microcode* microcode,
                                      uint8_t image[FT_MICROCODE_BYTES],
                                      ft_microcode_match* match) {
  return sc_microcode_store_load(microcode->flash, image, microcode->known,
                                 microcode->known_count, match);
}

sc_microcode_scanner sc_microcode_get_scanner(const sc_microcode* microcode) {
  return microcode->scanner;
}

sc_microcode_upload sc_microcode_get_upload(const sc_microcode* microcode) {
  return microcode->upload;
}

const ft_microcode_entry* sc_microcode_get_stored(
  const sc_microcode* microcode) {
  if(microcode->is_stored == false) return NULL;
  return microcode->stored;
}
