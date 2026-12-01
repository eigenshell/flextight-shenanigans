/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_MICROCODE_H
#define FTWEBD_MICROCODE_H

/* The scanner's microcode as Sancho keeps it (setup spec Part C): the
 * MICROCOD.3XX a user handed over once, stored in the state folder as
 * <state>/MICROCOD.3XX (only after ft_check_microcode passed; written
 * whole: .tmp, fsync, rename), and its route (plan seam S4):
 *
 *   GET  /setup/microcode   viewer; {"scanner":"loader|microcode|none",
 *                           "stored":null|{"sha256","version","models"},
 *                           "state":"idle|uploading|failed",
 *                           "error":null|".."}
 *   POST /setup/microcode   the controller's; the file's bytes: 400
 *                           {"error":"size","size":N} unless 65536; 422
 *                           {"error":"unknown","sha256":".."} unless on
 *                           the known list; 409 while a task is queued,
 *                           running or waiting, or an upload runs; 500
 *                           the store failed; else 202 {"stored":{..},
 *                           "uploading":bool}
 *
 * scanner: what answered at the last open (scanner.c's reopen); state:
 * the last upload of an image (any: a POST's, at start, at a reopen).
 * The upload is never the loop's: a POST hands it to the executor as its
 * job (sc_queue_post_job: all SCSI is the executor's; bring_up, under
 * the scanner's lock) and answers at once; every change of what GET
 * answers is an event "changed" with data "microcode" (sc_events), on
 * which the page asks GET again, until scanner is "microcode". When the scanner
 * already runs its microcode a POST only stores the file (uploading false): the
 * loader is never sent anything then.
 *
 * Locks: microcode's own is a leaf (nothing is called while it is held);
 * scanner.c calls in here with its scanner lock held, never the other
 * way. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_microcode.h"
#include "http.h"
#include "sc_events.h"
#include "sc_queue.h"

/* a failed upload's reason at its longest, NUL included */
#define MICROCODE_ERROR_MAX 200

/* What answered at the last open. */
typedef enum {
  /* nothing (or not opened yet) */
  MICROCODE_SCANNER_NONE,
  /* the boot loader ("SCSI Loader"): no microcode running */
  MICROCODE_SCANNER_LOADER,
  /* the microcode */
  MICROCODE_SCANNER_RUNNING
} microcode_scanner;

/* The last upload of an image. */
typedef enum {
  /* none yet, or the last one worked */
  MICROCODE_IDLE,
  /* one is asked for or on its way */
  MICROCODE_UPLOADING,
  /* the last one failed (the reason kept) */
  MICROCODE_FAILED
} microcode_upload;

/* Brings the scanner up with the stored image, under the scanner's lock
 * (scanner_bring_up): 0 when the microcode answers, -1 with reason
 * filled when it does not. */
typedef int32_t microcode_bring_up_function(char reason[MICROCODE_ERROR_MAX]);

/* Loads <state_dir>/MICROCOD.3XX when it is there (the folder must
 * exist): kept when ft_check_microcode passes, else said on stderr and
 * not used (a POST replaces it). bring_up: what a POST's job calls on
 * queue's executor; events: told of each change (SC_EVENTS_MICROCODE).
 * 0, or -1 when the file is there but cannot be read (said). */
int32_t microcode_init(const char* state_dir,
                       microcode_bring_up_function* bring_up, sc_queue* queue,
                       sc_events* events);

/* The stored image into image: true, or false when none is stored. */
bool microcode_copy_stored(uint8_t image[FT_MICROCODE_BYTES]);

/* scanner.c, at each open: what answered. */
void microcode_note_scanner(microcode_scanner seen);

/* scanner.c, at each upload of an image: MICROCODE_UPLOADING before it
 * sends, then MICROCODE_IDLE or MICROCODE_FAILED with error (NULL for
 * the other two). */
void microcode_note_upload(microcode_upload state, const char* error);

/* GET /setup/microcode. */
void microcode_get(sc_api_reply* reply);

/* POST /setup/microcode: body (length bytes) is the file; has_job:
 * sc_queue_has_job, read by the caller before the call. */
void microcode_post(sc_api_reply* reply, const char* body, size_t length,
                    bool has_job);

#endif
