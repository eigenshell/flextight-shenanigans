/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_SCANNER_H
#define SC_PICO_SCANNER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_api_reply.h"
#include "sc_events.h"
#include "sc_flash.h"
#include "sc_queue.h"

int32_t sc_pico_scanner_start(const sc_flash* data, sc_message_target message,
                              sc_events* events, sc_queue* queue,
                              const sc_queue_config* queue_config);

void sc_pico_scanner_get_microcode(sc_api_reply* reply);

void sc_pico_scanner_store_pausing_core1_and_upload_microcode(
  sc_api_reply* reply, const char* file_body, size_t file_bytes,
  bool has_queue_job);

#endif
