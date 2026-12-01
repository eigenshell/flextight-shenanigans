/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_microcode.h"

#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_microcode.h"
#include "io_scsi.h"
#include "io_scsi_pico.h"
#include "sancho.h"
#include "sc_firmware.h"
#include "sc_microcode.h"
#include "sc_pico_bridge.h"
#include "sc_pico_buffer.h"
#include "sc_pico_flash.h"
#include "sc_pico_log.h"
#include "sc_pico_net.h"
#include "sc_pico_wifi.h"

#define SHA256_LOGGED_CHARACTERS 16
#define INQUIRY_VENDOR_PRODUCT_REVISION_AT 8
#define INQUIRY_VENDOR_PRODUCT_REVISION_CHARACTERS 28
#define BUSY_HOST "busy: a USB host drives the scanner"
#define BUSY_UPLOAD "busy: the microcode is being uploaded to the scanner"
#define BUSY_STORING "busy: another file is being stored"

typedef struct microcode_glue {
  bool is_step_on;
  sc_flash flash;
  sc_microcode state;
  uint8_t reply_json_kept_until_sent[SC_MICROCODE_JSON_REPLY_MAX];
  io_scanner_handle scanner;
  sc_pico_http_site_inside_lwip_callbacks site;
  bool is_post_waiting_for_the_loop_to_store;
  uint32_t post_turn;
  uint32_t post_length;
  uint8_t* post_body;
  char last_said_line[SC_MICROCODE_ERROR_MAX];
  bool has_logged_scanner;
  sc_microcode_scanner logged_scanner;
} microcode_glue;

static microcode_glue glue;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static void log_each_line_keeping_the_last(void* context,
                                           sc_message_stream stream,
                                           const char* text) {
  microcode_glue* owner = context;
  (void)stream;
  const char* line = text;
  while(*line != 0) {
    const char* end = strchr(line, '\n');
    size_t length = end != NULL ? (size_t)(end - line) : strlen(line);
    if(length > 0) {
      sc_pico_log("microcode: %.*s", (int)length, line);
      size_t kept = length;
      if(kept >= sizeof owner->last_said_line) {
        kept = sizeof owner->last_said_line - 1;
      }
      memcpy(owner->last_said_line, line, kept);
      owner->last_said_line[kept] = 0;
    }
    if(end == NULL) break;
    line = end + 1;
  }
}

static const sc_message_target glue_messages = {log_each_line_keeping_the_last,
                                                &glue};

static const char* get_busy_reason_from_the_buffers_owner(void) {
  switch(sc_pico_buffer_owner_of()) {
    case SC_PICO_BUFFER_MICROCODE_UPLOAD:
      return BUSY_UPLOAD;
    case SC_PICO_BUFFER_MICROCODE_POST:
      return BUSY_STORING;
    case SC_PICO_BUFFER_FREE:
    case SC_PICO_BUFFER_BRIDGE_REQUEST:
    case SC_PICO_BUFFER_MICROCODE_BOOT_READ:
      break;
  }
  return BUSY_HOST;
}

static bool does_a_streaming_post_hold_the_upload_buffer(void) {
  return sc_pico_buffer_owner_of() == SC_PICO_BUFFER_MICROCODE_POST;
}

static sc_pico_http_body place_body(void* context,
                                    const sc_pico_http_request* request,
                                    uint8_t** buffer, sc_setup_reply* refusal) {
  (void)context;
  if(sc_microcode_takes_body(request->method, request->path) == false)
    return SC_PICO_HTTP_BODY_IN_SERVER_BUFFER;
  if(sc_microcode_refuse_size(request->content_length_or_0,
                              glue.reply_json_kept_until_sent, refusal))
    return SC_PICO_HTTP_BODY_DRAINED_THEN_REFUSED;
  uint8_t* lent = sc_pico_bridge_lend_buffer_unless_a_usb_host_has_the_port(
    SC_PICO_BUFFER_MICROCODE_POST);
  if(lent == NULL) {
    sc_microcode_refuse_busy(get_busy_reason_from_the_buffers_owner(),
                             glue.reply_json_kept_until_sent, refusal);
    return SC_PICO_HTTP_BODY_DRAINED_THEN_REFUSED;
  }
  glue.post_body = lent;
  *buffer = lent;
  return SC_PICO_HTTP_BODY_IN_SITE_BUFFER;
}

static void defer_the_flash_write_to_the_loop(
  const sc_pico_http_request* request, sc_setup_reply* reply) {
  glue.is_post_waiting_for_the_loop_to_store = true;
  glue.post_turn = request->turn_for_deferred_answer;
  glue.post_length = request->content_length_or_0;
  memset(reply, 0, sizeof *reply);
  reply->status = SC_PICO_HTTP_STATUS_DEFERRED;
}

static void answer(void* context, const sc_pico_http_request* request,
                   const uint8_t* body, sc_setup_reply* reply) {
  (void)context;
  (void)body;
  if(sc_microcode_takes_body(request->method, request->path)) {
    defer_the_flash_write_to_the_loop(request, reply);
    return;
  }
  sc_microcode_handle(&glue.state, request->method, request->path, NULL, 0,
                      glue.reply_json_kept_until_sent, reply);
}

static void drop_body(void* context) {
  (void)context;
  glue.is_post_waiting_for_the_loop_to_store = false;
  sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_POST);
}

static void store_post(void) {
  glue.is_post_waiting_for_the_loop_to_store = false;
  if(sc_pico_http_is_deferred_answer_awaited(glue.post_turn) == false) {
    sc_pico_log("microcode: a file's sender went away; not stored");
  } else {
    sc_setup_reply reply;
    sc_microcode_handle(&glue.state, "POST", "/setup/microcode", glue.post_body,
                        glue.post_length, glue.reply_json_kept_until_sent,
                        &reply);
    const ft_microcode_entry* stored = sc_microcode_get_stored(&glue.state);
    if(reply.status == 202 && stored != NULL) {
      sc_pico_log("microcode: stored %s (sha256 %.*s...)", stored->version,
                  SHA256_LOGGED_CHARACTERS, stored->file_sha256_lower_hex);
    } else {
      sc_pico_log("microcode: a file refused: %u %.*s", (unsigned)reply.status,
                  (int)reply.body_length, (const char*)reply.body);
    }
    sc_pico_http_send_deferred_answer_from_the_loop_if_awaited(glue.post_turn,
                                                               &reply);
  }
  sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_POST);
}

static sc_microcode_scanner probe(void) {
  if(glue.scanner != IO_NO_SCANNER) io_close_scanner(glue.scanner);
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, &glue_messages);
  glue.scanner = found.device_handle;
  if(found.device_handle == IO_NO_SCANNER) return SC_MICROCODE_SCANNER_NONE;
  if(found.is_loader != 0) return SC_MICROCODE_SCANNER_LOADER;
  return SC_MICROCODE_SCANNER_RUNNING;
}

static void log_scanner_when_changed(sc_microcode_scanner seen) {
  if(glue.has_logged_scanner && glue.logged_scanner == seen) return;
  glue.has_logged_scanner = true;
  glue.logged_scanner = seen;
  if(seen == SC_MICROCODE_SCANNER_NONE) {
    sc_pico_log("microcode: no scanner answers");
    return;
  }
  uint8_t inquiry[SC_KEPT_INQUIRY_LENGTH];
  sc_copy_kept_inquiry(inquiry);
  sc_pico_log(
    "microcode: SCSI ID %d answers \"%.*s\" (%s)", (int)glue.scanner,
    INQUIRY_VENDOR_PRODUCT_REVISION_CHARACTERS,
    (const char*)inquiry + INQUIRY_VENDOR_PRODUCT_REVISION_AT,
    seen == SC_MICROCODE_SCANNER_LOADER ? "its loader" : "the microcode");
}

static void upload_stored_image_to_loader(void) {
  uint8_t* image = sc_pico_bridge_lend_buffer_unless_a_usb_host_has_the_port(
    SC_PICO_BUFFER_MICROCODE_UPLOAD);
  if(image == NULL) {
    sc_microcode_ask_probe(&glue.state);
    return;
  }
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
    glue.last_said_line[0] = 0;
    sc_upload_result result = sc_upload_microcode(
      &glue.scanner, image, FT_MICROCODE_BYTES, &glue_messages, NULL);
    char reason[SC_MICROCODE_ERROR_MAX];
    switch(result) {
      case SC_UPLOAD_DONE:
        sc_pico_log("microcode: running");
        sc_microcode_note_upload(&glue.state, SC_MICROCODE_IDLE, NULL,
                                 now_ms());
        break;
      case SC_UPLOAD_FAILED:
      case SC_UPLOAD_BAD_IMAGE_NOTHING_SENT:
        if(glue.last_said_line[0] != 0) {
          snprintf(reason, sizeof reason, "the microcode upload failed: %s",
                   glue.last_said_line);
        } else {
          snprintf(reason, sizeof reason, "the microcode upload failed");
        }
        sc_pico_log("microcode: %s", reason);
        sc_microcode_note_upload(&glue.state, SC_MICROCODE_FAILED, reason,
                                 now_ms());
        break;
      case SC_UPLOAD_NO_MICROCODE_ANSWER:
        sc_pico_log("microcode: no answer within 30 s of the upload");
        sc_microcode_note_upload(
          &glue.state, SC_MICROCODE_FAILED,
          "the microcode did not answer within 30 s of the upload: power "
          "the scanner off (10 s or more) and on",
          now_ms());
        break;
    }
  }
  sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_UPLOAD);
}

void sc_pico_microcode_setup_after_the_bridge_and_wifi(void) {
  memset(&glue, 0, sizeof glue);
  glue.scanner = IO_NO_SCANNER;
  io_scsi_pico_start(sc_pico_bridge_get_bus_ops());
  if(sc_pico_flash_open_data_partition(&glue.flash) != 0) {
    sc_pico_log("microcode: flash below 4 MB, no data partition: off");
    return;
  }
  uint8_t* scratch = sc_pico_bridge_lend_buffer_unless_a_usb_host_has_the_port(
    SC_PICO_BUFFER_MICROCODE_BOOT_READ);
  if(scratch == NULL) {
    sc_pico_log("microcode: the bridge's buffer is busy at boot: off");
    return;
  }
  ft_microcode_match match;
  sc_microcode_loaded loaded =
    sc_microcode_init(&glue.state, &glue.flash, ft_microcode_tested,
                      ft_microcode_tested_count, scratch, &match);
  sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_BOOT_READ);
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
  glue.is_step_on = true;
  glue.site.place_body_or_null = place_body;
  glue.site.answer_now_or_defer = answer;
  glue.site.take_back_body_buffer_or_null = drop_body;
  glue.site.context = NULL;
  if(sc_pico_wifi_is_on() == false) {
    sc_pico_log("microcode: Wi-Fi off, no page (the upload still runs)");
  } else if(sc_pico_http_serve_station(&glue.site) != 0) {
    sc_pico_log("microcode: the station's HTTP server did not start");
  }
  sc_pico_log("microcode: a probe every %u s while no USB host has the port",
              (unsigned)(SC_MICROCODE_PROBE_MS / 1000u));
}

void sc_pico_microcode_poll_from_the_main_loop_never_a_command(void) {
  if(glue.is_step_on == false) return;
  if(glue.is_post_waiting_for_the_loop_to_store) {
    store_post();
    return;
  }
  if(sc_pico_bridge_is_usb_host_connected()) return;
  if(does_a_streaming_post_hold_the_upload_buffer()) return;
  if(sc_microcode_is_probe_due(&glue.state, now_ms()) == false) return;
  sc_microcode_scanner seen = probe();
  sc_microcode_note_scanner(&glue.state, seen, now_ms());
  log_scanner_when_changed(seen);
  if(sc_microcode_should_upload(&glue.state, now_ms()) == false) return;
  if(sc_pico_bridge_is_usb_host_connected()) {
    sc_microcode_ask_probe(&glue.state);
    return;
  }
  upload_stored_image_to_loader();
}
