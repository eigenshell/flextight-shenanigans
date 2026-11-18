/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_archive's sinks driven as sc_run_scan calls them, into a memory
 * writer: the DNG parses with ft_parse_dng and its pixels are ft_stream's
 * (within 1 DN); a writer failure stops the scan with its reason and
 * result; the header goes as one segment and each row as one. */
#include <stdlib.h>
#include <string.h>

#include "ft_develop.h"
#include "ft_dng.h"
#include "ft_image.h"
#include "ft_stream.h"
#include "sc_archive.h"
#include "test/ftest.h"

static uint8_t g_core[SC_FLATFIELD_CORE_BYTES_MAX] __attribute__((aligned(4)));

/* the ring seam (gap 2): heap here; counts what it took and gave, and
 * can refuse (the RP2350 with no PSRAM at bin 1) */
typedef struct test_rings {
  uint32_t taken, given, refuse_bin;
} test_rings;
static void* rings_take(void* c, size_t bytes, uint32_t bin) {
  test_rings* r = c;
  if(bin == r->refuse_bin) return NULL;
  r->taken++;
  return malloc(bytes);
}
static void rings_give(void* c, void* memory) {
  ((test_rings*)c)->given++;
  free(memory);
}
static test_rings g_rings;
static const sc_ring_allocator RINGS = {&g_rings, rings_take, rings_give};

typedef struct memory_writer {
  uint8_t* bytes;
  uint64_t total, at;
  uint32_t segments;
  /* fail the segment with this number (0: never), with result */
  uint32_t fail_segment;
  sc_upload_result fail_result;
  bool is_cancelled, is_ended;
} memory_writer;

static sc_upload_result mw_begin(void* c, uint64_t total,
                                 char r[SC_REASON_MAX]) {
  memory_writer* w = c;
  (void)r;
  w->bytes = malloc(total);
  w->total = total;
  return SC_UPLOAD_OK;
}

static sc_upload_result mw_segment(void* c, uint64_t length,
                                   sc_upload_source* source, void* sc,
                                   char r[SC_REASON_MAX]) {
  memory_writer* w = c;
  w->segments++;
  if(w->segments == w->fail_segment) {
    strcpy(r, "target: 507 insufficient storage");
    return w->fail_result;
  }
  CHECK(w->at + length <= w->total);
  source(sc, 0, w->bytes + w->at, (size_t)length);
  w->at += length;
  return SC_UPLOAD_OK;
}

static sc_upload_result mw_end(void* c, char r[SC_REASON_MAX]) {
  memory_writer* w = c;
  (void)r;
  CHECK(w->at == w->total);
  w->is_ended = true;
  return SC_UPLOAD_OK;
}

static void mw_cancel(void* c) { ((memory_writer*)c)->is_cancelled = true; }

/* one scan of pixels x lines at bin through the sinks; 0 when every
 * sink went through */
static int32_t run(sc_archive* a, memory_writer* w, uint32_t pixels,
                   uint32_t bin, uint32_t lines, const uint16_t* cal,
                   const uint16_t* raw) {
  sc_archive_writer writer = {w, mw_begin, mw_segment, mw_end, mw_cancel};
  CHECK(sc_archive_init(a, g_core, sizeof g_core, &RINGS, pixels, bin, 0, 3150,
                        "holder=h1 film=colour", "2026:11:15 10:00:00",
                        &writer) == 0);
  sc_scan_sinks s;
  memset(&s, 0, sizeof s);
  sc_archive_sinks(a, &s);
  uint32_t values = pixels * 3;
  uint8_t* line = malloc((size_t)values * 2);
  CHECK(s.calibration_begin(s.context) == 0);
  for(uint32_t l = 0; l < 250; l++) {
    for(uint32_t i = 0; i < values; i++) {
      line[2 * i] = (uint8_t)(cal[l * values + i] & 0xff);
      line[2 * i + 1] = (uint8_t)(cal[l * values + i] >> 8);
    }
    CHECK(s.calibration_line(s.context, line, values * 2) == 0);
  }
  s.calibration_end(s.context);
  int32_t rc = s.calibration_done(s.context);
  if(rc == 0) rc = s.image_begin(s.context, lines, (uint16_t)(values * 2));
  for(uint32_t l = 0; rc == 0 && l < lines; l++) {
    for(uint32_t i = 0; i < values; i++) {
      line[2 * i] = (uint8_t)(raw[l * values + i] & 0xff);
      line[2 * i + 1] = (uint8_t)(raw[l * values + i] >> 8);
    }
    rc = s.image_line(s.context, line, values * 2);
  }
  if(rc == 0) s.image_end(s.context, lines, lines, (uint16_t)(values * 2));
  free(line);
  return rc;
}

int main(void) {
  const uint32_t pixels = 23, bin = 2, lines = 40, values = pixels * 3;
  uint16_t* cal = malloc((size_t)250 * values * 2);
  for(uint32_t l = 0; l < 250; l++) {
    for(uint32_t i = 0; i < values; i++) {
      cal[l * values + i] = (uint16_t)(l < 190 ? 310 + i % 7 : 2900 + i * 3);
    }
  }
  uint16_t* raw = malloc((size_t)lines * values * 2);
  for(uint32_t i = 0; i < lines * values; i++) {
    raw[i] = (uint16_t)(400 + (i * 37) % 2400);
  }
  sc_archive a;
  memory_writer w;
  memset(&w, 0, sizeof w);
  CHECK(run(&a, &w, pixels, bin, lines, cal, raw) == 0);
  char reason[SC_REASON_MAX];
  CHECK(sc_archive_result(&a, reason) == SC_UPLOAD_OK);
  CHECK(w.is_ended && w.is_cancelled == false);
  /* the header and one segment per row (lines - 2k rows, k = 6) */
  CHECK(w.segments == 1 + (lines - 12));
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_parse_dng(w.bytes, w.total, &image, &e) == 0);
  CHECK(image.width == pixels && image.height == lines - 12);
  CHECK(strcmp(image.description, "holder=h1 film=colour") == 0);
  /* the reference: ft_stream over the same lines */
  ft_develop_options o;
  memset(&o, 0, sizeof o);
  o.bin = (int32_t)bin;
  ft_stream* ref = ft_open_stream(pixels, cal, 250, NULL, 0, &o, &e);
  float out[23 * 3];
  uint32_t row = 0;
  for(uint32_t l = 0; l < lines; l++) {
    if(ft_push_stream_line(ref, raw + l * values, out, &e) != 1) continue;
    for(uint32_t i = 0; i < values; i++) {
      float got = image.pixels[(size_t)row * values + i] * 65535.0f;
      CHECK_NEAR(got, ft_quantise_dng_sample(out[i]), 1.01);
    }
    row++;
  }
  ft_close_stream(ref);
  ft_free_image(&image);
  free(w.bytes);
  sc_archive_release(&a);

  /* a fatal segment: the scan stops, the reason and FATAL come back */
  memset(&w, 0, sizeof w);
  w.fail_segment = 5;
  w.fail_result = SC_UPLOAD_FATAL;
  CHECK(run(&a, &w, pixels, bin, lines, cal, raw) != 0);
  CHECK(sc_archive_result(&a, reason) == SC_UPLOAD_FATAL);
  CHECK(strcmp(reason, "target: 507 insufficient storage") == 0);
  sc_archive_abandon(&a);
  sc_archive_release(&a);
  CHECK(w.is_cancelled);
  free(w.bytes);
  /* every ring taken was given back (the first run's release is below) */
  CHECK(g_rings.taken == g_rings.given);
  /* the seam refuses the bin-1 ring (an RP2350 without PSRAM): the scan
   * is refused with the reason, before anything is written */
  g_rings.refuse_bin = 1;
  sc_archive_writer none = {&w, mw_begin, mw_segment, mw_end, mw_cancel};
  CHECK(sc_archive_init(&a, g_core, sizeof g_core, &RINGS, pixels, 1, 0, 6300,
                        "", "", &none) == -1);
  CHECK(strcmp(a.reason,
               "flatfield: no memory for the bin 1 ring "
               "(1656 B)") == 0);
  g_rings.refuse_bin = 0;
  free(cal);
  free(raw);
  return TEST_DONE();
}
