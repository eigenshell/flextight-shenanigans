/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_flatfield against ft_split_calibration and ft_stream (moved from
 * sancho/test/test_flatfield.c): synthetic .cal sets with half-lit
 * transition lines, raw lines line for line against ft_stream, then
 * every real .cal under notes/hw and notes/data/stream (skipped, said,
 * when absent: vendor data stays out of the repository). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_develop.h"
#include "ft_dng.h"
#include "ft_flatfield.h"
#include "ft_stream.h"
#include "test/ftest.h"

static uint8_t g_core[FT_FLATFIELD_CORE_BYTES_MAX] __attribute__((aligned(4)));
static uint8_t g_ring[FT_FLATFIELD_RING_BYTES_MAX] __attribute__((aligned(4)));
#define MEMORY g_core, sizeof g_core, g_ring, sizeof g_ring

/* ft's classify_lines rule, copied (doubles, the global range) */
static void reference_classes(const uint16_t* cal, uint32_t lines,
                              uint32_t values, uint8_t* classes) {
  double* means = malloc(lines * sizeof *means);
  double lo = 1e30, hi = -1e30;
  for(uint32_t l = 0; l < lines; l++) {
    double sum = 0;
    for(uint32_t i = 0; i < values; i++) sum += cal[(size_t)l * values + i];
    means[l] = sum / values;
    if(means[l] < lo) lo = means[l];
    if(means[l] > hi) hi = means[l];
  }
  double band = FT_CALIBRATION_BAND * (hi - lo);
  for(uint32_t l = 0; l < lines; l++) {
    classes[l] = FT_FLATFIELD_LINE_NEITHER;
    if(means[l] > hi - band) classes[l] = FT_FLATFIELD_LINE_WHITE;
    if(means[l] < lo + band) classes[l] = FT_FLATFIELD_LINE_DARK;
  }
  free(means);
}

/* runs cal (lines x pixels x 3, host u16) through ft_flatfield and
 * compares classes, dark and gain with ft_split_calibration */
static void check_set(const uint16_t* cal, uint32_t lines, uint32_t pixels,
                      uint32_t bin) {
  ft_flatfield f;
  ft_err reason;
  uint32_t values = pixels * 3;
  CHECK(ft_flatfield_init(&f, MEMORY, pixels, bin, 0, &reason) == 0);
  uint8_t* bytes = malloc((size_t)values * 2);
  for(uint32_t l = 0; l < lines; l++) {
    for(uint32_t i = 0; i < values; i++) {
      uint16_t v = cal[(size_t)l * values + i];
      bytes[2 * i] = (uint8_t)(v & 0xff);
      bytes[2 * i + 1] = (uint8_t)(v >> 8);
    }
    CHECK(ft_flatfield_calibration_line(&f, bytes, values * 2, &reason) == 0);
  }
  free(bytes);
  CHECK(ft_flatfield_calibration_done(&f, &reason) == 0);
  uint8_t* want = malloc(lines);
  reference_classes(cal, lines, values, want);
  CHECK(memcmp(f.classes, want, lines) == 0);
  free(want);
  float* dark = malloc(values * sizeof *dark);
  float* white = malloc(values * sizeof *white);
  ft_err e;
  CHECK(ft_split_calibration(cal, lines, pixels, dark, white, &e) == 0);
  for(uint32_t i = 0; i < values; i++) {
    float span = white[i] - dark[i];
    if(span < 1) span = 1;
    CHECK_NEAR(f.dark[i], dark[i], 1e-3);
    CHECK_NEAR(f.gain[i], 65535.0f / span, 1e-3 * 65535.0f / span);
  }
  free(dark);
  free(white);
}

/* 250 lines: dark to `rise`, one half-lit line, white, then (fall > 0)
 * one half-lit line and dark again (the bin 2 ".DDDD" tail) */
static uint16_t* synth_cal(uint32_t pixels, uint32_t rise, uint32_t fall) {
  uint32_t values = pixels * 3;
  uint16_t* cal = malloc((size_t)250 * values * 2);
  for(uint32_t l = 0; l < 250; l++) {
    for(uint32_t i = 0; i < values; i++) {
      uint32_t dark = 300 + (i * 7) % 40 + (l & 1);
      uint32_t white = 2700 + (i * 13) % 900 + (l % 3);
      uint32_t v = dark;
      if(l == rise) v = dark + (white - dark) * 87 / 100;
      if(l > rise) v = white;
      if(fall > 0 && l == fall) v = dark + (white - dark) / 2;
      if(fall > 0 && l > fall) v = dark;
      cal[(size_t)l * values + i] = (uint16_t)v;
    }
  }
  return cal;
}

/* raw lines through ft_flatfield and through ft_stream + quantise: every
 * value within 1 DN, the same rows, and the same 2k lines withheld */
static void check_stream(uint32_t bin) {
  const uint32_t pixels = 37, lines = 80, values = pixels * 3;
  const int32_t first_pixel = 5;
  uint16_t* cal = synth_cal(pixels, 185, 0);
  /* Faul Pixs: output px 4 in red, a run 9..10 in blue (bin-aware) */
  char faul[256];
  int length = snprintf(
    faul, sizeof faul,
    "Faul Pixs\n100\t0\n%d\t+999\n100\t0\n100\t0\n%d\t+999\n"
    "%d\t+999\n",
    (4 + first_pixel) * (int)bin + 144, (9 + first_pixel) * (int)bin + 144,
    (10 + first_pixel) * (int)bin + 144);
  ft_develop_options options;
  memset(&options, 0, sizeof options);
  options.first_pixel = first_pixel;
  options.bin = (int32_t)bin;
  ft_err e;
  ft_stream* reference =
    ft_open_stream(pixels, cal, 250, faul, (size_t)length, &options, &e);
  CHECK(reference != NULL);
  ft_flatfield f;
  ft_err reason;
  CHECK(ft_flatfield_init(&f, MEMORY, pixels, bin, first_pixel, &reason) == 0);
  CHECK(ft_flatfield_faulty_pixels(&f, (const uint8_t*)faul,
                                   (uint32_t)length) == 3);
  CHECK(f.repair_count[0] == 1 && f.repairs[0][0].pixel == 4);
  CHECK(f.repair_count[1] == 0 && f.repair_count[2] == 2);
  CHECK(f.repairs[2][0].left == 8 && f.repairs[2][0].right == 11);
  uint8_t bytes[37 * 6];
  memset(bytes, 0, sizeof bytes);
  /* an image line before the calibration is refused */
  CHECK(ft_flatfield_image_line(&f, bytes, values * 2, &reason) == -1);
  for(uint32_t l = 0; l < 250; l++) {
    for(uint32_t i = 0; i < values; i++) {
      bytes[2 * i] = (uint8_t)(cal[l * values + i] & 0xff);
      bytes[2 * i + 1] = (uint8_t)(cal[l * values + i] >> 8);
    }
    CHECK(ft_flatfield_calibration_line(&f, bytes, values * 2, &reason) == 0);
  }
  CHECK(ft_flatfield_calibration_done(&f, &reason) == 0);
  float out[37 * 3];
  uint16_t raw[37 * 3];
  uint32_t rows = 0;
  for(uint32_t l = 0; l < lines; l++) {
    for(uint32_t i = 0; i < values; i++) {
      raw[i] = (uint16_t)(250 + (l * 131 + i * 977) % 4000);
      bytes[2 * i] = (uint8_t)(raw[i] & 0xff);
      bytes[2 * i + 1] = (uint8_t)(raw[i] >> 8);
    }
    int32_t want = ft_push_stream_line(reference, raw, out, &e);
    int32_t got = ft_flatfield_image_line(&f, bytes, values * 2, &reason);
    CHECK(got == want);
    if(got == 1) rows++;
    for(uint32_t i = 0; got == 1 && i < values; i++) {
      int32_t expected = ft_quantise_dng_sample(out[i]);
      int32_t diff = (int32_t)f.line[i] - expected;
      CHECK(diff >= -1 && diff <= 1);
    }
  }
  CHECK(rows == lines - 2 * (12 / bin));
  CHECK(ft_flatfield_image_line(&f, bytes, values * 2 - 2, &reason) == -1);
  ft_close_stream(reference);
  free(cal);
}

/* every real .cal in the list file (one path per line) */
static void check_real(const char* list) {
  FILE* paths = fopen(list, "r");
  if(paths == NULL) {
    printf("test_flatfield: no %s: real .cal files skipped\n", list);
    return;
  }
  char path[1024];
  uint32_t checked = 0;
  while(fgets(path, sizeof path, paths) != NULL) {
    path[strcspn(path, "\n")] = 0;
    FILE* file = fopen(path, "rb");
    if(file == NULL) continue;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    uint16_t* cal = malloc((size_t)size);
    CHECK(fread(cal, 1, (size_t)size, file) == (size_t)size);
    fclose(file);
    uint32_t pixels = (uint32_t)(size / 250 / 6);
    if(pixels > 0 && pixels <= FT_FLATFIELD_PIXELS_MAX) {
      check_set(cal, 250, pixels, 1);
      checked++;
    }
    free(cal);
  }
  fclose(paths);
  if(checked == 0) {
    printf("test_flatfield: no real .cal files: skipped\n");
    return;
  }
  printf("test_flatfield: %u real .cal files match\n", (unsigned)checked);
}

/* a dark line 0, then lines 1 and 2 20 DN higher (under the floor's
 * band): the streaming rule never takes those for white */
static void check_dark_not_white(void) {
  const uint32_t pixels = 40, values = pixels * 3;
  uint8_t line[240];
  ft_flatfield f;
  ft_err reason;
  CHECK(ft_flatfield_init(&f, MEMORY, pixels, 1, 0, &reason) == 0);
  for(uint32_t l = 0; l < 3; l++) {
    uint16_t v = (uint16_t)(l == 0 ? 300 : 320);
    for(uint32_t i = 0; i < values; i++) {
      line[2 * i] = (uint8_t)(v & 0xff);
      line[2 * i + 1] = (uint8_t)(v >> 8);
    }
    CHECK(ft_flatfield_calibration_line(&f, line, values * 2, &reason) == 0);
  }
  (void)ft_flatfield_calibration_done(&f, &reason);
  CHECK(f.white_count == 0);
  for(uint32_t l = 0; l < 3; l++)
    CHECK(f.classes[l] != FT_FLATFIELD_LINE_WHITE);
  CHECK(f.classes[0] == FT_FLATFIELD_LINE_DARK);
}

int main(int argc, char** argv) {
  uint16_t* cal = synth_cal(40, 185, 0);
  check_set(cal, 250, 40, 1);
  free(cal);
  cal = synth_cal(40, 120, 244);
  check_set(cal, 250, 40, 2);
  free(cal);
  /* too few white lines: refused with the counts */
  cal = synth_cal(40, 245, 0);
  ft_flatfield f;
  ft_err reason;
  uint8_t line[240];
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 1, 0, &reason) == 0);
  for(uint32_t l = 0; l < 250; l++) {
    for(uint32_t i = 0; i < 120; i++) {
      line[2 * i] = (uint8_t)(cal[l * 120 + i] & 0xff);
      line[2 * i + 1] = (uint8_t)(cal[l * 120 + i] >> 8);
    }
    CHECK(ft_flatfield_calibration_line(&f, line, 240, &reason) == 0);
  }
  CHECK(ft_flatfield_calibration_done(&f, &reason) == -1);
  CHECK(strcmp(reason.message, "calibration: 245 dark / 4 white lines") == 0);
  free(cal);
  /* a wrong length is refused */
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 1, 0, &reason) == 0);
  CHECK(ft_flatfield_calibration_line(&f, line, 238, &reason) == -1);
  /* memory too small, bad bin */
  CHECK(ft_flatfield_init(&f, g_core, 100, g_ring, sizeof g_ring, 40, 1, 0,
                          &reason) == -1);
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 5, 0, &reason) == -1);
  /* the ring is its own region: too small or missing is refused */
  CHECK(ft_flatfield_init(&f, g_core, sizeof g_core, g_ring, 100, 40, 1, 0,
                          &reason) == -1);
  CHECK(ft_flatfield_init(&f, g_core, sizeof g_core, NULL, 0, 40, 1, 0,
                          &reason) == -1);
  CHECK(ft_flatfield_core_bytes(40, 5) == 0);
  CHECK(ft_flatfield_ring_bytes(40, 5) == 0);
  CHECK(ft_flatfield_core_bytes(10000, 1) <= FT_FLATFIELD_CORE_BYTES_MAX);
  CHECK(ft_flatfield_ring_bytes(10000, 1) == FT_FLATFIELD_RING_BYTES_MAX);
  CHECK(ft_flatfield_ring_bytes(10001, 1) == 0);
  /* bin 2 needs half bin 1's ring (gap 2: SRAM at bin 2 on the RP2350) */
  CHECK(ft_flatfield_ring_bytes(3225, 2) == (size_t)3 * 6 * 3225 * 2);
  check_stream(1);
  check_stream(2);
  check_stream(3);
  check_stream(12);
  /* the static RAM a 26 mm frame window takes (gap 2), for the record */
  printf(
    "test_flatfield: state %zu B; 6449 px bin 1: core %zu + ring %zu B;"
    " 3225 px bin 2: core %zu + ring %zu B\n",
    sizeof(ft_flatfield), ft_flatfield_core_bytes(6449, 1),
    ft_flatfield_ring_bytes(6449, 1), ft_flatfield_core_bytes(3225, 2),
    ft_flatfield_ring_bytes(3225, 2));
  check_dark_not_white();
  if(argc > 1) check_real(argv[1]);
  return TEST_DONE();
}
