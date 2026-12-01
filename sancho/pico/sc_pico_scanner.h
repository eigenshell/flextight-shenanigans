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

#define SC_PICO_SCANNER_WARM_LAMP_FIRST_HOLD_MS 10000
#define SC_PICO_SCANNER_COLD_LAMP_HOLD_AFTER_UPLOAD_MS 35000

int32_t sc_pico_scanner_start(const sc_flash* data, sc_message_target message,
                              sc_events* events, sc_queue* queue,
                              const sc_queue_config* queue_config);

void sc_pico_scanner_get_microcode(sc_api_reply* reply);

/* POST /setup/microcode, on core 0 (the flash write pauses core 1) */
void sc_pico_scanner_store_and_upload_microcode(sc_api_reply* reply,
                                                const char* file_body,
                                                size_t file_bytes,
                                                bool has_queue_job);

#endif
