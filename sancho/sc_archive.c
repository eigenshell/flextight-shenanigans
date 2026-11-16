/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_archive.h"

#include <stdio.h>
#include <string.h>

/* the first failure kept, with its result */
static int32_t fail(sc_archive* archive, sc_upload_result result,
                    const char* reason) {
  if(archive->result == SC_UPLOAD_OK) {
    archive->result = result;
    snprintf(archive->reason, SC_REASON_MAX, "%s", reason);
  }
  return -1;
}

int32_t sc_archive_init(sc_archive* archive, void* core, size_t core_bytes,
                        const sc_ring_allocator* rings, uint32_t pixels,
                        uint32_t bin, int32_t first_pixel, uint32_t ppi,
                        const char* description, const char* date_time,
                        const sc_archive_writer* writer) {
  memset(archive, 0, sizeof *archive);
  archive->writer = *writer;
  archive->rings = *rings;
  archive->ppi = ppi;
  snprintf(archive->description, sizeof archive->description, "%s",
           description);
  snprintf(archive->date_time, sizeof archive->date_time, "%s", date_time);
  char reason[SC_REASON_MAX];
  size_t ring_bytes = sc_flatfield_ring_bytes(pixels, bin);
  if(ring_bytes > 0) {
    archive->ring = rings->take(rings->context, ring_bytes, bin);
  }
  if(ring_bytes > 0 && archive->ring == NULL) {
    snprintf(reason, sizeof reason,
             "flatfield: no memory for the bin %u ring (%zu B)", (unsigned)bin,
             ring_bytes);
    return fail(archive, SC_UPLOAD_FAILED, reason);
  }
  if(sc_flatfield_init(&archive->flatfield, core, core_bytes, archive->ring,
                       ring_bytes, pixels, bin, first_pixel, reason) != 0) {
    sc_archive_release(archive);
    return fail(archive, SC_UPLOAD_FAILED, reason);
  }
  return 0;
}

void sc_archive_release(sc_archive* archive) {
  if(archive->ring != NULL) {
    archive->rings.give(archive->rings.context, archive->ring);
  }
  archive->ring = NULL;
}

static void take_faulty(void* context, const uint8_t* table, uint32_t length) {
  sc_archive* archive = context;
  sc_flatfield_faulty_pixels(&archive->flatfield, table, length);
}

static int32_t begin_calibration(void* context) {
  (void)context;
  return 0;
}

static int32_t take_calibration_line(void* context, const uint8_t* line,
                                     uint32_t length) {
  sc_archive* archive = context;
  char reason[SC_REASON_MAX];
  if(sc_flatfield_calibration_line(&archive->flatfield, line, length, reason) !=
     0) {
    return fail(archive, SC_UPLOAD_FAILED, reason);
  }
  return 0;
}

static void end_calibration(void* context) { (void)context; }

static int32_t finish_calibration(void* context) {
  sc_archive* archive = context;
  char reason[SC_REASON_MAX];
  if(sc_flatfield_calibration_done(&archive->flatfield, reason) != 0) {
    return fail(archive, SC_UPLOAD_FAILED, reason);
  }
  return 0;
}

static void header_source(void* context, uint64_t offset, uint8_t* buffer,
                          size_t length) {
  const sc_archive* archive = context;
  sc_dng_read_header(&archive->dng, offset, buffer, (uint32_t)length);
}

static void row_source(void* context, uint64_t offset, uint8_t* buffer,
                       size_t length) {
  const sc_archive* archive = context;
  sc_dng_read_row(archive->flatfield.line, offset, buffer, (uint32_t)length);
}

static int32_t begin_image(void* context, int64_t lines,
                           uint16_t block_length) {
  sc_archive* archive = context;
  char reason[SC_REASON_MAX];
  int64_t withheld = 2 * (int64_t)archive->flatfield.row_offset;
  if(block_length != archive->flatfield.values * 2 || lines <= withheld) {
    snprintf(reason, sizeof reason,
             "archive: %lld lines of %u B, not more than %lld of %u B",
             (long long)lines, (unsigned)block_length, (long long)withheld,
             (unsigned)(archive->flatfield.values * 2));
    return fail(archive, SC_UPLOAD_FAILED, reason);
  }
  sc_dng_info info = {archive->flatfield.pixels, (uint32_t)(lines - withheld),
                      archive->ppi, archive->description, archive->date_time};
  if(sc_dng_init(&archive->dng, &info, reason) != 0) {
    return fail(archive, SC_UPLOAD_FAILED, reason);
  }
  sc_upload_result result = archive->writer.begin(
    archive->writer.context, sc_dng_total_length(&archive->dng), reason);
  if(result != SC_UPLOAD_OK) return fail(archive, result, reason);
  archive->is_begun = true;
  result = archive->writer.segment(archive->writer.context,
                                   sc_dng_header_length(&archive->dng),
                                   header_source, archive, reason);
  if(result != SC_UPLOAD_OK) return fail(archive, result, reason);
  return 0;
}

static int32_t take_image_line(void* context, const uint8_t* line,
                               uint32_t length) {
  sc_archive* archive = context;
  char reason[SC_REASON_MAX];
  int32_t ready =
    sc_flatfield_image_line(&archive->flatfield, line, length, reason);
  if(ready < 0) return fail(archive, SC_UPLOAD_FAILED, reason);
  if(ready == 0) return 0;
  sc_upload_result result =
    archive->writer.segment(archive->writer.context, archive->dng.row_bytes,
                            row_source, archive, reason);
  if(result != SC_UPLOAD_OK) return fail(archive, result, reason);
  archive->rows_written++;
  return 0;
}

static void end_image(void* context, int64_t kept, int64_t wanted,
                      uint16_t block_length) {
  sc_archive* archive = context;
  (void)block_length;
  char reason[SC_REASON_MAX];
  if(kept != wanted || archive->rows_written != archive->dng.height) {
    fail(archive, SC_UPLOAD_FAILED, SC_ARCHIVE_STOPPED);
    return;
  }
  sc_upload_result result =
    archive->writer.end(archive->writer.context, reason);
  if(result != SC_UPLOAD_OK) {
    fail(archive, result, reason);
    return;
  }
  archive->is_ended = true;
}

void sc_archive_sinks(sc_archive* archive, sc_scan_sinks* sinks) {
  sinks->context = archive;
  sinks->faulty_pixels = take_faulty;
  sinks->calibration_begin = begin_calibration;
  sinks->calibration_line = take_calibration_line;
  sinks->calibration_end = end_calibration;
  sinks->calibration_done = finish_calibration;
  sinks->image_begin = begin_image;
  sinks->image_line = take_image_line;
  sinks->image_end = end_image;
}

sc_upload_result sc_archive_result(const sc_archive* archive,
                                   char reason[SC_REASON_MAX]) {
  if(archive->result != SC_UPLOAD_OK) {
    snprintf(reason, SC_REASON_MAX, "%s", archive->reason);
    return archive->result;
  }
  if(archive->is_ended == false) {
    snprintf(reason, SC_REASON_MAX, "%s", SC_ARCHIVE_STOPPED);
    return SC_UPLOAD_FAILED;
  }
  reason[0] = 0;
  return SC_UPLOAD_OK;
}

void sc_archive_abandon(sc_archive* archive) {
  if(archive->is_begun && archive->is_ended == false) {
    archive->writer.cancel(archive->writer.context);
  }
  archive->is_begun = false;
}
