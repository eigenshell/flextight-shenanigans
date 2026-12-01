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

/* Keeps data (the data partition: the stored image), message (what
 * the scanner says) and events (told of each change of the microcode's
 * state: SC_EVENTS_SETUP_MICROCODE), looks for a stored image. Before the
 * queue starts. */
void sc_pico_scanner_init(const sc_flash* data, sc_message_function* message,
                          sc_events* events);

/* The queue whose executor runs the jobs (after sc_queue_init); the
 * first open is posted as its first job (the queue started). */
void sc_pico_scanner_start(sc_queue* queue);

sc_queue_scanner sc_pico_scanner_for_queue(void);

void sc_pico_scanner_get_microcode(sc_api_reply* reply);

/* POST /setup/microcode, on core 0 (the flash write pauses core 1) */
void sc_pico_scanner_store_and_upload_microcode(sc_api_reply* reply,
                                                const char* file_body,
                                                size_t file_bytes,
                                                bool has_queue_job);

#endif
