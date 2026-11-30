/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_STORE_H
#define SC_MICROCODE_STORE_H

/* The scanner section of Sancho's data partition (setup spec Part C,
 * plan S2): the MICROCOD.3XX a user handed over, kept as an sc_record
 * (two copies, A/B, each with sc_record's header and CRC) at
 * SC_MICROCODE_STORE_OFFSET. Portable: no heap, no stdio.
 *
 * The payload is the image itself, exactly FT_MICROCODE_BYTES and no
 * header of its own. What it is (sha256, version, models) is worked out
 * again from its bytes against the known list at every load, so a list
 * that dropped the image never leaves a stale claim on flash, and the
 * whole payload fits one 64 KiB buffer (the Pico bridge's).
 *
 *   0x10000  copy A: sc_record header (20 bytes), then the 65536 bytes
 *   0x21000  copy B: the same
 *
 * Each copy is 68 KiB (17 sectors of 4 KiB); the section ends at
 * 0x32000, inside the 256 KiB partition. A network reset (Part A) wipes
 * only the config record; a full reset calls sc_microcode_store_wipe. */

#include <stdint.h>

#include "ft_microcode.h"
#include "sc_flash.h"

/* copy A's first byte in the data partition (plan S2) */
#define SC_MICROCODE_STORE_OFFSET 0x10000u
/* each copy's bytes, header included: 17 sectors */
#define SC_MICROCODE_STORE_COPY_BYTES 0x11000u

/* What sc_microcode_store_save did. */
typedef enum sc_microcode_saved {
  /* written and read back: the image is the stored one now */
  SC_MICROCODE_SAVED,
  /* the check refused it (match says why: its size, or a sha256 on no
   * list): nothing was written */
  SC_MICROCODE_SAVE_REFUSED,
  /* the flash failed (or the partition is too small for the section):
   * the image stored before, if any, is still the stored one */
  SC_MICROCODE_SAVE_FAILED
} sc_microcode_saved;

/* What sc_microcode_store_load found. */
typedef enum sc_microcode_loaded {
  /* a stored image that passes the check: in image, match says which */
  SC_MICROCODE_LOADED,
  /* nothing stored (never saved, wiped, or both copies broken) */
  SC_MICROCODE_NONE,
  /* an image is stored but fails the check now (the known list no
   * longer has it): not to be used; match names its size and sha256 */
  SC_MICROCODE_REJECTED,
  /* the flash failed to read, or the section does not fit it */
  SC_MICROCODE_LOAD_FAILED
} sc_microcode_loaded;

/* Checks image (ft_check_microcode against known), and only when it
 * passes writes it as the section's next copy.
 * flash        the data partition (plan S2)
 * image        the file's bytes (NULL only with length 0)
 * length       its bytes
 * known        the known list (ft_microcode_known; a test's own list)
 * known_count  entries in known
 * match        receives the check's result (the sha256 always)
 * Returns what happened. */
sc_microcode_saved sc_microcode_store_save(const sc_flash* flash,
                                           const uint8_t* image,
                                           uint32_t length,
                                           const ft_microcode_entry* known,
                                           uint32_t known_count,
                                           ft_microcode_match* match);

/* Reads the stored image into image and checks it again against known.
 * image  receives it (FT_MICROCODE_BYTES; its bytes are undefined
 *        unless LOADED)
 * match  receives the check's result (filled for LOADED and REJECTED)
 * Returns what it found. */
sc_microcode_loaded sc_microcode_store_load(const sc_flash* flash,
                                            uint8_t image[FT_MICROCODE_BYTES],
                                            const ft_microcode_entry* known,
                                            uint32_t known_count,
                                            ft_microcode_match* match);

/* Erases both copies (a full reset). 0, or -1 (the flash failed). */
int32_t sc_microcode_store_wipe(const sc_flash* flash);

#endif
