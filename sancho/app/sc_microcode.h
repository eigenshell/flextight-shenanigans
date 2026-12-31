/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_H
#define SC_MICROCODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_microcode.h"
#include "sc_api_reply.h"
#include "sc_conn.h"
#include "sc_events.h"
#include "sc_flash.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "sc_scanner.h"

#define SC_MICROCODE_REASON_BYTES 160

typedef struct sc_microcode_config {
  const sc_flash* data;
  const uint8_t* data_mapped_or_null;
  const ft_microcode_entry* known;
  uint32_t known_count;
  sc_queue* queue;
  sc_events* events;
  const sc_platform* platform;
} sc_microcode_config;

void sc_microcode_init(const sc_microcode_config* config_outliving_the_run);

sc_scanner_image sc_microcode_image(void);

sc_scanner_watcher sc_microcode_watcher(void);

void sc_microcode_get(sc_api_reply* reply);

sc_conn_body_destination sc_microcode_upload_destination(
  sc_api_reply* refusal, uint64_t declared_length_bytes,
  bool has_job_read_before_the_call, const char* unverified_phrase_or_empty);

void sc_microcode_send(sc_api_reply* reply, bool has_job_read_before_the_call);

bool sc_microcode_is_stored(void);

int32_t sc_microcode_import_if_none_stored(
  const uint8_t* image, size_t length_bytes,
  char reason_when_not_imported[SC_MICROCODE_REASON_BYTES]);

#endif
