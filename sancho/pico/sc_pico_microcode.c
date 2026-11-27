/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_microcode.h"

#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../ftio/io_scsi.h"
#include "ft_microcode.h"
#include "io_scsi_pico.h"
#include "sancho.h"
#include "sc_firmware.h"
#include "sc_microcode.h"
#include "sc_pico_bridge.h"
#include "sc_pico_flash.h"
#include "sc_pico_log.h"
#include "sc_pico_net.h"
#include "sc_pico_wifi.h"

/* the part of a sha256 the log shows */
#define SHA256_LOGGED_CHARACTERS 16
/* the INQUIRY answer's vendor, product and revision: bytes 8..35 */
#define INQUIRY_NAME_AT 8
#define INQUIRY_NAME_CHARACTERS 28
/* the 409's reasons */
#define BUSY_HOST "busy: a USB host drives the scanner"
#define BUSY_UPLOAD "busy: the microcode is being uploaded to the scanner"
#define BUSY_STORING "busy: another file is being stored"

/* Everything this module keeps. */
typedef struct microcode_glue {
  /* false without a data partition: the step is off */
  bool is_ready;
  /* the data partition (plan S2) */
  sc_flash flash;
  /* the step's rules and state */
  sc_microcode state;
  /* the station's HTTP site */
  sc_pico_http_site site;
  /* the bridge's buffer is lent for a POST's body: from its headers
   * until the main loop stored it (or the client went away) */
  bool is_holding_body;
  /* the whole body is in: the next poll stores it and answers */
  bool is_post_pending;
  /* that POST's turn and bytes, and where they are */
  uint32_t post_turn;
  uint32_t post_length;
  uint8_t* post_body;
  /* an upload runs (the buffer is lent for its image) */
  bool is_uploading;
  /* the last line sc_upload_microcode said (a failure's reason) */
  char last_line[SC_MICROCODE_ERROR_MAX];
  /* what the last probe saw, as logged: only changes are logged */
  bool has_logged_scanner;
  sc_microcode_scanner logged_scanner;
} microcode_glue;

static microcode_glue glue;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

/* libsancho's words (one or more lines) into the log, one line each;
 * the last one kept as a failure's reason */
static void log_message(sc_message_stream stream, const char* text) {
  (void)stream;
  const char* line = text;
  while(*line != 0) {
    const char* end = strchr(line, '\n');
    size_t length = end != NULL ? (size_t)(end - line) : strlen(line);
    if(length > 0) {
      sc_pico_log("microcode: %.*s", (int)length, line);
      size_t kept = length;
      if(kept >= sizeof glue.last_line) kept = sizeof glue.last_line - 1;
      memcpy(glue.last_line, line, kept);
      glue.last_line[kept] = 0;
    }
    if(end == NULL) break;
    line = end + 1;
  }
}

/* ---- the station's site (inside lwIP callbacks) ------------------------ */

/* why a POST cannot have the buffer now */
static const char* get_busy_reason(void) {
  if(glue.is_uploading) return BUSY_UPLOAD;
  if(glue.is_holding_body) return BUSY_STORING;
  return BUSY_HOST;
}

static sc_pico_http_body place_body(void* context,
                                    const sc_pico_http_request* request,
                                    uint8_t** buffer, sc_setup_reply* refusal) {
  (void)context;
  if(sc_microcode_takes_body(request->method, request->path) == false)
    return SC_PICO_HTTP_BODY_OWN;
  if(sc_microcode_refuse_size(&glue.state, request->content_length, refusal))
    return SC_PICO_HTTP_BODY_REFUSED;
  /* the reason first: lending changes it */
  const char* busy = get_busy_reason();
  uint8_t* lent = sc_pico_bridge_lend_buffer();
  if(lent == NULL) {
    sc_microcode_refuse_busy(&glue.state, busy, refusal);
    return SC_PICO_HTTP_BODY_REFUSED;
  }
  glue.is_holding_body = true;
  glue.post_body = lent;
  *buffer = lent;
  return SC_PICO_HTTP_BODY_SITE;
}

static void answer(void* context, const sc_pico_http_request* request,
                   const uint8_t* body, sc_setup_reply* reply) {
  (void)context;
  (void)body;
  if(sc_microcode_takes_body(request->method, request->path)) {
    /* the file is in the lent buffer: the main loop checks and stores
     * it (a flash write, never inside an lwIP callback) and answers */
    glue.is_post_pending = true;
    glue.post_turn = request->turn;
    glue.post_length = request->content_length;
    memset(reply, 0, sizeof *reply);
    return;
  }
  sc_microcode_handle(&glue.state, request->method, request->path, NULL, 0,
                      now_ms(), reply);
}

static void drop_body(void* context) {
  (void)context;
  glue.is_holding_body = false;
  glue.is_post_pending = false;
  sc_pico_bridge_return_buffer();
}

/* ---- the main loop's work ----------------------------------------------- */

/* A POST's file: checked and stored, then answered (unless its client
 * went away: then nothing is stored, the user sends it again). */
static void store_post(void) {
  glue.is_post_pending = false;
  if(sc_pico_http_is_answer_awaited(glue.post_turn) == false) {
    sc_pico_log("microcode: a file's sender went away; not stored");
  } else {
    sc_setup_reply reply;
    sc_microcode_handle(&glue.state, "POST", "/setup/microcode", glue.post_body,
                        glue.post_length, now_ms(), &reply);
    const ft_microcode_entry* stored = sc_microcode_get_stored(&glue.state);
    if(reply.status == 202 && stored != NULL) {
      sc_pico_log("microcode: stored %s (sha256 %.*s...)", stored->version,
                  SHA256_LOGGED_CHARACTERS, stored->sha256);
    } else {
      sc_pico_log("microcode: a file refused: %u %.*s", (unsigned)reply.status,
                  (int)reply.body_length, (const char*)reply.body);
    }
    sc_pico_http_answer(glue.post_turn, &reply);
  }
  glue.is_holding_body = false;
  sc_pico_bridge_return_buffer();
}

/* What answers on the bus now (SC_PREFER_MICROCODE: the microcode
 * wins over a loader). */
static sc_microcode_scanner probe(void) {
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, log_message);
  if(found.device_handle == IO_NO_SCANNER) return SC_MICROCODE_SCANNER_NONE;
  if(found.is_loader != 0) return SC_MICROCODE_SCANNER_LOADER;
  return SC_MICROCODE_SCANNER_RUNNING;
}

static void log_scanner(sc_microcode_scanner seen) {
  if(glue.has_logged_scanner && glue.logged_scanner == seen) return;
  glue.has_logged_scanner = true;
  glue.logged_scanner = seen;
  if(seen == SC_MICROCODE_SCANNER_NONE) {
    sc_pico_log("microcode: no scanner answers");
    return;
  }
  uint8_t inquiry[SC_KEPT_INQUIRY_LENGTH];
  sc_get_kept_inquiry(inquiry);
  sc_pico_log(
    "microcode: SCSI ID %d answers \"%.*s\" (%s)", (int)g_io_scanner,
    INQUIRY_NAME_CHARACTERS, (const char*)inquiry + INQUIRY_NAME_AT,
    seen == SC_MICROCODE_SCANNER_LOADER ? "its loader" : "the microcode");
}

/* The stored image to the loader (the last probe saw it). */
static void upload(void) {
  uint8_t* image = sc_pico_bridge_lend_buffer();
  if(image == NULL) {
    /* a host came, or a POST holds the buffer: once more next pass */
    sc_microcode_ask_probe(&glue.state);
    return;
  }
  glue.is_uploading = true;
  ft_microcode_match match;
  sc_microcode_loaded loaded = sc_microcode_load(&glue.state, image, &match);
  if(loaded != SC_MICROCODE_LOADED) {
    sc_pico_log("microcode: the stored image cannot be read back (%d)",
                (int)loaded);
    sc_microcode_note_upload(&glue.state, SC_MICROCODE_FAILED,
                             "the stored microcode cannot be read back",
                             now_ms());
  } else {
    sc_pico_log("microcode: the scanner waits in its loader: uploading %s",
                match.entry->version);
    sc_microcode_note_upload(&glue.state, SC_MICROCODE_UPLOADING, NULL,
                             now_ms());
    glue.last_line[0] = 0;
    sc_upload_result result =
      sc_upload_microcode(image, FT_MICROCODE_BYTES, log_message, NULL);
    char reason[SC_MICROCODE_ERROR_MAX];
    switch(result) {
      case SC_UPLOAD_DONE:
        sc_pico_log("microcode: running");
        sc_microcode_note_upload(&glue.state, SC_MICROCODE_IDLE, NULL,
                                 now_ms());
        break;
      case SC_UPLOAD_FAILED:
      case SC_UPLOAD_BAD_IMAGE:
        /* ftwebd's words, and libsancho's last line for the why */
        if(glue.last_line[0] != 0) {
          snprintf(reason, sizeof reason, "the microcode upload failed: %s",
                   glue.last_line);
        } else {
          snprintf(reason, sizeof reason, "the microcode upload failed");
        }
        sc_pico_log("microcode: %s", reason);
        sc_microcode_note_upload(&glue.state, SC_MICROCODE_FAILED, reason,
                                 now_ms());
        break;
      case SC_UPLOAD_NO_ANSWER:
        sc_pico_log("microcode: no answer within 30 s of the upload");
        sc_microcode_note_upload(
          &glue.state, SC_MICROCODE_FAILED,
          "the microcode did not answer within 30 s of the upload: power "
          "the scanner off (10 s or more) and on",
          now_ms());
        break;
    }
  }
  glue.is_uploading = false;
  sc_pico_bridge_return_buffer();
}

/* ---- public ---------------------------------------------------------------
 */

void sc_pico_microcode_setup(void) {
  memset(&glue, 0, sizeof glue);
  io_scsi_pico_start(sc_pico_bridge_get_bus());
  if(sc_pico_flash_open(&glue.flash) != 0) {
    sc_pico_log("microcode: flash below 4 MB, no data partition: off");
    return;
  }
  /* at boot no host has the port yet: the buffer is free */
  uint8_t* scratch = sc_pico_bridge_lend_buffer();
  if(scratch == NULL) {
    sc_pico_log("microcode: the bridge's buffer is busy at boot: off");
    return;
  }
  ft_microcode_match match;
  sc_microcode_loaded loaded =
    sc_microcode_init(&glue.state, &glue.flash, ft_microcode_known,
                      ft_microcode_known_count, scratch, &match);
  sc_pico_bridge_return_buffer();
  switch(loaded) {
    case SC_MICROCODE_LOADED:
      sc_pico_log("microcode: stored %s (sha256 %.*s...)", match.entry->version,
                  SHA256_LOGGED_CHARACTERS, match.sha256);
      break;
    case SC_MICROCODE_NONE:
      sc_pico_log("microcode: none stored (http://<station address>/)");
      break;
    case SC_MICROCODE_REJECTED:
      sc_pico_log(
        "microcode: the stored image (sha256 %.*s...) is not on the "
        "known list: not used",
        SHA256_LOGGED_CHARACTERS, match.sha256);
      break;
    case SC_MICROCODE_LOAD_FAILED:
      sc_pico_log("microcode: the scanner section cannot be read");
      break;
  }
  glue.is_ready = true;
  glue.site.place_body = place_body;
  glue.site.answer = answer;
  glue.site.drop_body = drop_body;
  glue.site.context = NULL;
  if(sc_pico_wifi_is_on() == false) {
    sc_pico_log("microcode: Wi-Fi off, no page (the upload still runs)");
  } else if(sc_pico_http_serve_station(&glue.site) != 0) {
    sc_pico_log("microcode: the station's HTTP server did not start");
  }
  sc_pico_log("microcode: a probe every %u s while no USB host has the port",
              (unsigned)(SC_MICROCODE_PROBE_MS / 1000u));
}

void sc_pico_microcode_poll(void) {
  if(glue.is_ready == false) return;
  if(glue.is_post_pending) {
    store_post();
    return;
  }
  /* a host may drive the scanner: nothing on the bus from here */
  if(sc_pico_bridge_is_host_connected()) return;
  /* a POST's body streams in: the upload would need the buffer */
  if(glue.is_holding_body) return;
  if(sc_microcode_is_probe_due(&glue.state, now_ms()) == false) return;
  sc_microcode_scanner seen = probe();
  sc_microcode_note_scanner(&glue.state, seen, now_ms());
  log_scanner(seen);
  if(sc_microcode_should_upload(&glue.state, now_ms()) == false) return;
  /* a host that came during the probe goes first */
  if(sc_pico_bridge_is_host_connected()) {
    sc_microcode_ask_probe(&glue.state);
    return;
  }
  upload();
}
