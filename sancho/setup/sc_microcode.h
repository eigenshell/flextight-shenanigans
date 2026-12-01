/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_H
#define SC_MICROCODE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_microcode.h"
#include "sc_flash.h"
#include "sc_microcode_store.h"
#include "sc_setup.h"

#define SC_MICROCODE_PROBE_MS 10000u
#define SC_MICROCODE_RETRY_MS 60000u
#define SC_MICROCODE_ATTEMPTS 3u
#define SC_MICROCODE_ERROR_MAX 200
#define SC_MICROCODE_JSON_REPLY_MAX 640

typedef enum sc_microcode_scanner {
  SC_MICROCODE_SCANNER_NONE,
  SC_MICROCODE_SCANNER_LOADER,
  SC_MICROCODE_SCANNER_RUNNING
} sc_microcode_scanner;

typedef enum sc_microcode_upload {
  SC_MICROCODE_IDLE,
  SC_MICROCODE_UPLOADING,
  SC_MICROCODE_FAILED
} sc_microcode_upload;

typedef struct sc_microcode {
  const sc_flash* flash;
  const ft_microcode_entry* known;
  uint32_t known_count;
  bool is_stored;
  const ft_microcode_entry* stored_entry;
  sc_microcode_scanner scanner_at_last_probe;
  sc_microcode_upload last_upload;
  char last_upload_error[SC_MICROCODE_ERROR_MAX];
  bool has_probed;
  uint32_t last_probe_end_ms;
  bool is_next_probe_at_once;
  uint32_t failed_uploads_to_this_loader;
  uint32_t last_failure_end_ms;
  uint8_t last_reply_json[SC_MICROCODE_JSON_REPLY_MAX];
} sc_microcode;

sc_microcode_loaded sc_microcode_init(
  sc_microcode* microcode, const sc_flash* flash_that_outlives_microcode,
  const ft_microcode_entry* known_that_outlives_microcode, uint32_t known_count,
  uint8_t scratch_image_out[FT_MICROCODE_BYTES], ft_microcode_match* match_out);

/* Answers one request on the station.
 * method       "GET", "POST", ...
 * path         the request target; a "?query" is ignored
 * body         the request body (NULL when body_length is 0); for POST
 *              /setup/microcode the file, checked and stored here (the
 *              flash is written: call it outside any SCSI command)
 * body_length  its bytes
 * now_ms       a millisecond clock (the cadence's)
 * reply        receives the answer (always filled); its body lasts
 *              until the next call that fills a reply */
void sc_microcode_handle(sc_microcode* microcode, const char* method,
                         const char* path, const uint8_t* body,
                         uint32_t body_length, uint32_t now_ms,
                         sc_setup_reply* reply);

bool sc_microcode_takes_body(const char* method, const char* path);

bool sc_microcode_refuse_size(sc_microcode* microcode, uint32_t content_length,
                              sc_setup_reply* reply);

void sc_microcode_refuse_busy(sc_microcode* microcode,
                              const char* platform_busy_reason,
                              sc_setup_reply* reply);

bool sc_microcode_is_probe_due(const sc_microcode* microcode, uint32_t now_ms);

void sc_microcode_ask_probe(sc_microcode* microcode);

void sc_microcode_note_scanner(sc_microcode* microcode,
                               sc_microcode_scanner seen,
                               uint32_t probe_end_ms);

bool sc_microcode_should_upload(const sc_microcode* microcode, uint32_t now_ms);

void sc_microcode_note_upload(sc_microcode* microcode,
                              sc_microcode_upload state,
                              const char* error_or_null, uint32_t now_ms);

sc_microcode_loaded sc_microcode_load(const sc_microcode* microcode,
                                      uint8_t image_out[FT_MICROCODE_BYTES],
                                      ft_microcode_match* match_out);

sc_microcode_scanner sc_microcode_get_scanner(const sc_microcode* microcode);
sc_microcode_upload sc_microcode_get_upload(const sc_microcode* microcode);

const ft_microcode_entry* sc_microcode_get_stored(
  const sc_microcode* microcode);

#endif
