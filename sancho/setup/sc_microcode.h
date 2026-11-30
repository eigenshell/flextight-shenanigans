/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_H
#define SC_MICROCODE_H

/* The microcode step on Sancho itself (setup spec Part C, plan S4),
 * without HTTP and without SCSI: the platform's server hands each
 * request on the station to sc_microcode_handle and sends the reply it
 * fills; the platform's main loop asks sc_microcode_is_probe_due and
 * sc_microcode_should_upload, talks to the scanner itself
 * (sc_find_and_open_scanner, sc_upload_microcode) and notes what it saw.
 * The image lives in the scanner section (sc_microcode_store.h).
 * Portable: no heap, no stdio, no clock (every call that needs the time
 * gets it). Not thread-safe: one thread, or one lock, for every call.
 *
 *   GET  /                  the upload page (gzip, sc_microcode_page.h)
 *   GET  /setup/microcode   {"scanner":"loader|microcode|none",
 *                           "stored":null|{"sha256","version","models"},
 *                           "state":"idle|uploading|failed",
 *                           "error":null|".."}
 *   POST /setup/microcode   the file's bytes: 400 {"error":"size",
 *                           "size":N} unless exactly 65536; 422
 *                           {"error":"unknown","sha256":".."} unless on
 *                           the known list; 409 {"error":".."} while
 *                           busy (sc_microcode_refuse_busy, the
 *                           platform's reason); 500 {"error":".."} the
 *                           flash failed; 202 {"stored":{..},
 *                           "uploading":bool}
 *
 * scanner: what the last probe saw. "uploading" in a 202 is true when
 * that was the loader: the upload follows at the next probe. With no
 * scanner the image is only stored; it goes up when the loader answers.
 * Never while the microcode runs.
 *
 * Cadence: a probe every SC_MICROCODE_PROBE_MS (the first at once, and
 * at once after a POST stored an image); an upload when the probe saw
 * the loader and an image is stored. A failed upload is tried again
 * SC_MICROCODE_RETRY_MS later, SC_MICROCODE_ATTEMPTS times in all; then
 * not until the scanner was seen as something else (switched off, or
 * its microcode runs) or a new image is stored. */

#include <stdbool.h>
#include <stdint.h>

#include "ft_microcode.h"
#include "sc_flash.h"
#include "sc_microcode_store.h"
#include "sc_setup.h"

/* the time between two probes */
#define SC_MICROCODE_PROBE_MS 10000u
/* the wait after a failed upload before the next one */
#define SC_MICROCODE_RETRY_MS 60000u
/* uploads to one loader before Sancho waits for a power cycle */
#define SC_MICROCODE_ATTEMPTS 3u
/* a failed upload's reason at its longest, NUL included */
#define SC_MICROCODE_ERROR_MAX 200
/* a JSON reply at its longest */
#define SC_MICROCODE_REPLY_MAX 640

/* What answered the last probe. */
typedef enum sc_microcode_scanner {
  /* nothing (or no probe yet) */
  SC_MICROCODE_SCANNER_NONE,
  /* the boot loader ("SCSI Loader"): no microcode running */
  SC_MICROCODE_SCANNER_LOADER,
  /* the microcode */
  SC_MICROCODE_SCANNER_RUNNING
} sc_microcode_scanner;

/* The last upload of the stored image. */
typedef enum sc_microcode_upload {
  /* none yet, or the last one worked */
  SC_MICROCODE_IDLE,
  /* one is asked for (a POST to the loader) or on its way */
  SC_MICROCODE_UPLOADING,
  /* the last one failed (the reason kept) */
  SC_MICROCODE_FAILED
} sc_microcode_upload;

/* The step's state: the caller owns it and hands it to every call.
 * Fields are sc_microcode's; read them only through the functions. */
typedef struct sc_microcode {
  /* the data partition and the known list, as given to init */
  const sc_flash* flash;
  const ft_microcode_entry* known;
  uint32_t known_count;
  /* an image is stored and passes the check: stored is its entry */
  bool is_stored;
  const ft_microcode_entry* stored;
  /* what answered the last probe */
  sc_microcode_scanner scanner;
  /* the last upload, and its reason when it failed */
  sc_microcode_upload upload;
  char error[SC_MICROCODE_ERROR_MAX];
  /* a probe has run; probed_ms is when the last one ended */
  bool is_probed;
  uint32_t probed_ms;
  /* the next probe runs at once (a POST stored an image) */
  bool is_probe_asked;
  /* failed uploads to the loader seen now, and when the last ended */
  uint32_t failed_attempts;
  uint32_t failed_ms;
  /* the last JSON reply's text */
  char reply_text[SC_MICROCODE_REPLY_MAX];
} sc_microcode;

/* Starts the step: reads the scanner section and keeps what it holds
 * when it passes the check (a stored image that no longer does is not
 * used). Nothing is written.
 * microcode    receives the state
 * flash        the data partition; it must outlive microcode
 * known        the known list (ft_microcode_known; a test's own); it
 *              must outlive microcode
 * known_count  entries in known
 * image        FT_MICROCODE_BYTES of scratch for the read (its bytes
 *              afterwards: the stored image when LOADED)
 * match        receives the check's result (for the caller's log)
 * Returns what the section held (SC_MICROCODE_LOADED: is_stored). */
sc_microcode_loaded sc_microcode_init(sc_microcode* microcode,
                                      const sc_flash* flash,
                                      const ft_microcode_entry* known,
                                      uint32_t known_count,
                                      uint8_t image[FT_MICROCODE_BYTES],
                                      ft_microcode_match* match);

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

/* true for POST /setup/microcode: its body is the file (the platform
 * needs a FT_MICROCODE_BYTES place for it) */
bool sc_microcode_takes_body(const char* method, const char* path);

/* Before the file's body is read: true, with reply the 400
 * {"error":"size","size":N}, when content_length is not
 * FT_MICROCODE_BYTES (the body need not be kept); false otherwise. */
bool sc_microcode_refuse_size(sc_microcode* microcode, uint32_t content_length,
                              sc_setup_reply* reply);

/* reply: 409 {"error":why}, why being the platform's reason it cannot
 * take the file now (a USB host drives the scanner, an upload runs) */
void sc_microcode_refuse_busy(sc_microcode* microcode, const char* why,
                              sc_setup_reply* reply);

/* true when the main loop should look for the scanner now */
bool sc_microcode_is_probe_due(const sc_microcode* microcode, uint32_t now_ms);

/* The probe at once, whatever the time (the platform could not do what
 * the last one asked for, e.g. no buffer for the upload). */
void sc_microcode_ask_probe(sc_microcode* microcode);

/* What a probe saw (now_ms: when it ended). Anything but the loader
 * ends a series of failed uploads; an upload a POST asked for that
 * meets no loader ends as failed (nothing answered) or idle (the
 * microcode runs already). */
void sc_microcode_note_scanner(sc_microcode* microcode,
                               sc_microcode_scanner seen, uint32_t now_ms);

/* true when the last probe saw the loader, an image is stored, and the
 * failed uploads to this loader leave another try now */
bool sc_microcode_should_upload(const sc_microcode* microcode, uint32_t now_ms);

/* An upload of the stored image: SC_MICROCODE_UPLOADING before it
 * sends, then SC_MICROCODE_IDLE (the microcode answers: scanner becomes
 * running) or SC_MICROCODE_FAILED with error (kept, cut to
 * SC_MICROCODE_ERROR_MAX; NULL for the other two). */
void sc_microcode_note_upload(sc_microcode* microcode,
                              sc_microcode_upload state, const char* error,
                              uint32_t now_ms);

/* The stored image for an upload: the section read again and checked
 * (as sc_microcode_store_load) into image. */
sc_microcode_loaded sc_microcode_load(const sc_microcode* microcode,
                                      uint8_t image[FT_MICROCODE_BYTES],
                                      ft_microcode_match* match);

/* What the last probe saw, and the last upload's state (for logs). */
sc_microcode_scanner sc_microcode_get_scanner(const sc_microcode* microcode);
sc_microcode_upload sc_microcode_get_upload(const sc_microcode* microcode);

/* The stored image's entry, or NULL when none is stored. */
const ft_microcode_entry* sc_microcode_get_stored(
  const sc_microcode* microcode);

#endif
