/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An image streamed into a flash region (an update slot) as it arrives
 * (notes/specs/2026-11-23-sancho-pico-update-design.md, flow 3): chunks
 * of any size; each sector erased just before its first page is
 * programmed; whole pages programmed; every byte hashed (SHA-256) on the
 * way. At the end the region is read back and hashed again. Any
 * refusal, flash failure, overflow or mismatch erases every sector this
 * write touched and ends it. Only the region given is touched, never
 * anything outside it (the running slot is another region). No heap:
 * the caller owns the struct (static storage is fine). */
#ifndef SC_SLOT_H
#define SC_SLOT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "sc_flash.h"

/* a SHA-256 digest's bytes */
#define SC_SHA256_BYTES 32
/* a flash program unit at its largest: the page not yet programmed waits
 * in the writer (256 on the RP2350) */
#define SC_SLOT_PAGE_MAX 256

/* SHA-256 as the platform does it (mbedTLS's PSA: sc_update_psa.h; on
 * the Pico perhaps the RP2350's SHA-256 block): one digest at a time in
 * context. Each function returns 0, or -1 when it failed. */
typedef struct sc_sha256 {
  /* begins a new digest (an unfinished one is dropped) */
  int32_t (*start)(void* context);
  /* adds length bytes of data to the digest */
  int32_t (*add)(void* context, const uint8_t* data, uint32_t length);
  /* the digest of everything added since start; the digest ends */
  int32_t (*finish)(void* context, uint8_t digest[SC_SHA256_BYTES]);
  /* the platform's handle, passed back to each call */
  void* context;
} sc_sha256;

/* One write of an image into a region. */
typedef struct sc_slot_writer {
  /* the region written; NULL: not writing (never started, or ended) */
  const sc_flash* slot;
  /* the digest the image's bytes go through */
  const sc_sha256* sha256;
  /* the image's length and SHA-256, as the signed manifest says */
  uint32_t image_bytes;
  uint8_t image_sha256[SC_SHA256_BYTES];
  /* bytes of the image taken so far (sc_slot_add) */
  uint32_t received_bytes;
  /* bytes of the image read back and hashed again so far
   * (sc_slot_read_back) */
  uint32_t read_back_bytes;
  /* every byte came and was programmed: the region is being read back */
  bool is_reading_back;
  /* bytes programmed so far, from offset 0: whole pages */
  uint32_t programmed_bytes;
  /* every sector below this offset may have been changed by this write
   * (erased, programmed): what a failure erases */
  uint32_t touched_bytes;
  /* the bytes of the next page, not programmed yet */
  uint8_t page[SC_SLOT_PAGE_MAX];
  /* how many of them there are */
  uint32_t page_fill;
} sc_slot_writer;

/* Starts writing an image into slot. Nothing is erased yet.
 *
 * writer        receives the write (its old contents are dropped)
 * slot          the region (an update slot), alive until the write ends
 * sha256        the digest, alive until the write ends; its context is
 *               the write's until then (no other digest meanwhile)
 * image_bytes   the image's length, 1..slot->size
 * image_sha256  the image's SHA-256, as the signed manifest says
 * error         why it was refused
 *
 * Returns 0, or -1 (nothing touched) when the image is empty or bigger
 * than the region, the region's geometry is not one this writer handles
 * (page_bytes 1..SC_SLOT_PAGE_MAX, sector_bytes a multiple of it,
 * size a multiple of sector_bytes), or the digest does not start. */
int32_t sc_slot_start(sc_slot_writer* writer, const sc_flash* slot,
                      const sc_sha256* sha256, uint32_t image_bytes,
                      const uint8_t image_sha256[SC_SHA256_BYTES],
                      ft_err* error);

/* The next length bytes of the image (any length, 0 too). Programs each
 * page as it fills, erasing its sector first when the page starts one.
 *
 * Returns 0, or -1 when the write is not running, more bytes came than
 * image_bytes, or the flash or the digest failed: then what this write
 * touched is erased and the write ends. */
int32_t sc_slot_add(sc_slot_writer* writer, const uint8_t* data,
                    uint32_t length, ft_err* error);

/* After the last byte: the last part page programmed (0xFF after the
 * image's end) and the digest of the bytes that came compared with
 * image_sha256. Then the region is read back (sc_slot_read_back).
 *
 * Returns 0, or -1 when the write was not taking bytes, fewer came than
 * image_bytes, the digest differs, or the flash or the digest failed:
 * then what this write touched is erased and the write ends. */
int32_t sc_slot_finish(sc_slot_writer* writer, ft_err* error);

/* Where sc_slot_read_back is. */
typedef enum sc_slot_progress {
  /* more of the region to read: call again */
  SC_SLOT_MORE,
  /* the region holds exactly the image: the write ended, the image
   * stays */
  SC_SLOT_DONE,
  /* the region does not read back as the image (a page that did not
   * program right), or the flash or the digest failed: what this write
   * touched is erased, the write ended (error says why) */
  SC_SLOT_FAILED
} sc_slot_progress;

/* After sc_slot_finish: the next at most max_bytes (1..) of the region
 * read back through the digest; after the last, the digest compared
 * with image_sha256. In steps, so a caller with one loop (the Pico's)
 * serves the network in between. SC_SLOT_FAILED also when the write is
 * not reading back. */
sc_slot_progress sc_slot_read_back(sc_slot_writer* writer, uint32_t max_bytes,
                                   ft_err* error);

/* Stops a write: what it touched is erased (best effort: a failing
 * erase leaves it as it is) and the write ends. Safe on a write that
 * is not running. */
void sc_slot_abort(sc_slot_writer* writer);

#endif
