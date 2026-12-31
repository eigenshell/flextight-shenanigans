/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SCANNER_H
#define SC_SCANNER_H

#include <stdbool.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_queue.h"

#define SC_SCANNER_WARM_LAMP_FIRST_HOLD_MS 10000
#define SC_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS 35000
#define SC_SCANNER_REASON_BYTES 200

typedef enum sc_scanner_seen {
  SC_SCANNER_SEEN_NONE,
  SC_SCANNER_SEEN_LOADER,
  SC_SCANNER_SEEN_RUNNING
} sc_scanner_seen;

typedef enum sc_scanner_upload {
  SC_SCANNER_UPLOAD_IDLE,
  SC_SCANNER_UPLOAD_RUNNING,
  SC_SCANNER_UPLOAD_FAILED
} sc_scanner_upload;

typedef struct sc_scanner_image {
  void* context;
  const uint8_t* (*borrow_or_null)(void* context,
                                   char reason[SC_SCANNER_REASON_BYTES]);
  void (*give_back)(void* context, const uint8_t* image);
} sc_scanner_image;

typedef struct sc_scanner_watcher {
  void* context;
  void (*note_seen)(void* context, sc_scanner_seen seen);
  void (*note_upload)(void* context, sc_scanner_upload upload,
                      const char* error_or_null);
} sc_scanner_watcher;

typedef struct sc_scanner_config {
  sc_message_target message;
  sc_scanner_image image;
  sc_scanner_watcher watcher;
} sc_scanner_config;

void sc_scanner_init(const sc_scanner_config* config_outliving_the_run);

sc_queue_scanner sc_scanner_for_queue(void);

bool sc_scanner_post_first_open(sc_queue* queue);

int32_t sc_scanner_bring_up(char reason[SC_SCANNER_REASON_BYTES]);

int32_t sc_scanner_send_the_stored_microcode(
  char reason[SC_SCANNER_REASON_BYTES]);

void sc_scanner_close(void);

#endif
