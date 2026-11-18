/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_ARCHIVE_H
#define SC_ARCHIVE_H

/* One archive scan (archive spec decisions 1, 2, 8): the scan's sinks
 * (sc_run.h) feed sc_flatfield; image_begin lays out the DNG (sc_dng)
 * and opens the writer with the file's total; the header goes as one
 * segment, then each realigned row as one segment (so a writer that
 * retries re-reads only that row: spec gap 9). The writer is the
 * caller's: a local file (ftwebd --archive). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_dng.h"
#include "sc_flatfield.h"
#include "sc_queue.h"
#include "sc_run.h"

/* the reason of a scan that stopped early with no failure of the
 * archive's own (its lines short of the window) */
#define SC_ARCHIVE_STOPPED "scan stopped"

typedef enum {
  SC_WRITE_OK = 0,
  /* this file failed; reason says why */
  SC_WRITE_FAILED = -1
} sc_write_result;

/* fills buffer with bytes [offset, offset + length) of the segment */
typedef void sc_write_source(void* context, uint64_t offset, uint8_t* buffer,
                             size_t length);

typedef struct sc_archive_writer {
  void* context;
  sc_write_result (*begin)(void* context, uint64_t total,
                           char reason[SC_REASON_MAX]);
  sc_write_result (*segment)(void* context, uint64_t length,
                             sc_write_source* source, void* source_context,
                             char reason[SC_REASON_MAX]);
  sc_write_result (*end)(void* context, char reason[SC_REASON_MAX]);
  /* after a failure or an abort: drop what was written (best effort) */
  void (*cancel)(void* context);
} sc_archive_writer;

/* The ring's allocation seam (spec gap 2, decided 2026-11-15): the
 * colour-row ring of sc_flatfield_ring_bytes(pixels, bin) comes from
 * here, so it can live elsewhere than the core. Debian (outputs.c): one
 * static buffer of SC_FLATFIELD_RING_BYTES_MAX at every bin. RP2350:
 * SRAM at bin 2 and up; PSRAM at bin 1 on the RP2350B board revision
 * (HARDWARE-PENDING, not built). take: NULL when there is none (the
 * scan is refused "flatfield: no memory for the bin <b> ring"); give:
 * after the scan, whatever happened. */
typedef struct sc_ring_allocator {
  void* context;
  void* (*take)(void* context, size_t bytes, uint32_t bin);
  void (*give)(void* context, void* memory);
} sc_ring_allocator;

typedef struct sc_archive {
  sc_flatfield flatfield;
  /* the seam and what it gave (NULL: nothing to give back) */
  sc_ring_allocator rings;
  void* ring;
  sc_dng dng;
  sc_archive_writer writer;
  uint32_t ppi;
  char description[SC_DNG_DESCRIPTION_MAX];
  char date_time[20];
  /* the writer's begin went through (cancel then needed) */
  bool is_begun, is_ended;
  uint32_t rows_written;
  /* the first failure: its result and reason */
  sc_write_result result;
  char reason[SC_REASON_MAX];
} sc_archive;

/* Starts one archive scan of pixels x bin (the window's fields), first
 * pixel first_pixel, at ppi. core: sc_flatfield_core_bytes (SRAM); the
 * ring from rings (taken here, given back by sc_archive_release). 0, or
 * -1 with archive->reason. */
int32_t sc_archive_init(sc_archive* archive, void* core, size_t core_bytes,
                        const sc_ring_allocator* rings, uint32_t pixels,
                        uint32_t bin, int32_t first_pixel, uint32_t ppi,
                        const char* description, const char* date_time,
                        const sc_archive_writer* writer);

/* After the scan (kept or abandoned): the ring given back. Safe twice. */
void sc_archive_release(sc_archive* archive);

/* The sinks for sc_run_scan (context = archive). */
void sc_archive_sinks(sc_archive* archive, sc_scan_sinks* sinks);

/* After the scan: SC_WRITE_OK when every row went and the writer
 * ended, else the first failure (reason copied). A scan that stopped
 * early with no failure of its own: FAILED "scan stopped". */
sc_write_result sc_archive_result(const sc_archive* archive,
                                  char reason[SC_REASON_MAX]);

/* The scan did not finish (close with keep false): cancel the writer if
 * it began and has not ended. */
void sc_archive_abandon(sc_archive* archive);

#endif
