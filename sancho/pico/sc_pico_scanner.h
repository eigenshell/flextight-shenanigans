/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scanner on the server firmware (the Pico port, Parts C and G):
 * ftwebd's scanner.c and microcode.c for the Pico. All SCSI is the
 * executor's (core 1): the queue's scans and parks, and as its jobs the
 * first open at boot and the upload after a POST. The microcode image
 * lives in the data partition's scanner section (sc_microcode_store.h),
 * read in place (XIP), never copied to RAM.
 *
 *   GET  /setup/microcode   viewer; {"scanner":"loader|microcode|none",
 *                           "stored":null|{"sha256","version","models"},
 *                           "state":"idle|uploading|failed",
 *                           "error":null|".."}
 *   POST /setup/microcode   the controller's; as ftwebd's (microcode.h)
 *
 * The scanner is opened again (and a loader gets the image) before a
 * scan when it was absent or the last scan or park failed, so one
 * switched on late or power-cycled comes back. */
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

/* the least hold of the first scan: ft's default (a warm lamp) */
#define SC_PICO_SCANNER_FIRST_HOLD_MS 10000
/* after a microcode upload the lamp is cold (ft's FIRST_HOLD_COLD) */
#define SC_PICO_SCANNER_COLD_HOLD_MS 35000

/* Keeps data (the data partition: the stored image), message (what
 * the scanner says) and events (told of each change of the microcode's
 * state: SC_EVENTS_MICROCODE), looks for a stored image. Before the
 * queue starts. */
void sc_pico_scanner_init(const sc_flash* data, sc_message_function* message,
                          sc_events* events);

/* The queue whose executor runs the jobs (after sc_queue_init); the
 * first open is posted as its first job (the queue started). */
void sc_pico_scanner_start(sc_queue* queue);

/* The functions sc_queue_config.scanner takes. */
sc_queue_scanner sc_pico_scanner_for_queue(void);

/* GET /setup/microcode. */
void sc_pico_scanner_get_microcode(sc_api_reply* reply);

/* POST /setup/microcode: body (length bytes) is the file; has_job:
 * sc_queue_has_job. Stores it (core 0: the flash write pauses core 1),
 * then posts the upload to the executor. */
void sc_pico_scanner_post_microcode(sc_api_reply* reply, const char* body,
                                    size_t length, bool has_job);

#endif
