/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_develop.h"
#include "ft_dng.h"
#include "ft_flatfield.h"
#include "ft_noise_model.h"
#include "ft_stream.h"
#include "test/ftest.h"

static uint8_t g_core[FT_FLATFIELD_CORE_BYTES_MAX] __attribute__((aligned(4)));
static uint8_t g_ring[FT_FLATFIELD_RING_BYTES_MAX] __attribute__((aligned(4)));
#define MEMORY g_core, sizeof g_core, g_ring, sizeof g_ring

static void check_flatfield_matches_split_calibration(const uint16_t* cal,
                                                      uint32_t lines,
                                                      uint32_t pixels,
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
  ft_classify_calibration_lines(cal, lines, pixels, want);
  CHECK(memcmp(f.calibration_line_classes, want, lines) == 0);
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

static uint16_t* synth_cal_with_lit_rise_and_half_lit_fall(
  uint32_t pixels, uint32_t rise_line, uint32_t fall_line_or_0) {
  uint32_t rise = rise_line, fall = fall_line_or_0;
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

static void check_flatfield_matches_stream_within_1_dn(uint32_t bin) {
  const uint32_t pixels = 37, lines = 80, values = pixels * 3;
  const int32_t first_pixel = 5;
  uint16_t* cal = synth_cal_with_lit_rise_and_half_lit_fall(pixels, 185, 0);
  const int32_t red_faulty_pixel = 4, blue_faulty_first = 9;
  const int32_t blue_faulty_last = 10, first_ccd_pixel = 144;
  char faul[256];
  int length =
    snprintf(faul, sizeof faul,
             "Faul Pixs\n100\t0\n%d\t+999\n100\t0\n100\t0\n%d\t+999\n"
             "%d\t+999\n",
             (red_faulty_pixel + first_pixel) * (int)bin + first_ccd_pixel,
             (blue_faulty_first + first_pixel) * (int)bin + first_ccd_pixel,
             (blue_faulty_last + first_pixel) * (int)bin + first_ccd_pixel);
  ft_develop_options options;
  memset(&options, 0, sizeof options);
  options.window_first_pixel = first_pixel;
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
  CHECK(f.repair_count[0] == 1 && f.repairs[0][0].output_pixel == 4);
  CHECK(f.repair_count[1] == 0 && f.repair_count[2] == 2);
  CHECK(f.repairs[2][0].left_good_pixel == 8 &&
        f.repairs[2][0].right_good_pixel == 11);
  uint8_t bytes[37 * 6];
  memset(bytes, 0, sizeof bytes);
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
      int32_t diff = (int32_t)f.corrected_line[i] - expected;
      CHECK(diff >= -1 && diff <= 1);
    }
  }
  CHECK(rows == lines - 2 * (12 / bin));
  CHECK(ft_flatfield_image_line(&f, bytes, values * 2 - 2, &reason) == -1);
  ft_close_stream(reference);
  free(cal);
}

static void check_every_real_cal_in_list(const char* list_one_path_per_line) {
  const char* list = list_one_path_per_line;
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
    if(pixels > 0 && pixels <= FT_FLATFIELD_WINDOW_PIXELS_MAX) {
      check_flatfield_matches_split_calibration(cal, 250, pixels, 1);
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

static void test_lines_20_dn_above_dark_are_not_white_before_a_lit_line(void) {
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
    CHECK(f.calibration_line_classes[l] != FT_FLATFIELD_LINE_WHITE);
  CHECK(f.calibration_line_classes[0] == FT_FLATFIELD_LINE_DARK);
}

static void load_calibration(ft_flatfield* f, const uint16_t* cal) {
  ft_err reason;
  uint8_t line[240];
  for(uint32_t l = 0; l < 250; l++) {
    for(uint32_t i = 0; i < 120; i++) {
      line[2 * i] = (uint8_t)(cal[l * 120 + i] & 0xff);
      line[2 * i + 1] = (uint8_t)(cal[l * 120 + i] >> 8);
    }
    CHECK(ft_flatfield_calibration_line(f, line, 240, &reason) == 0);
  }
}

static void test_too_few_white_lines_are_refused_with_the_counts(void) {
  uint16_t* cal = synth_cal_with_lit_rise_and_half_lit_fall(40, 245, 0);
  ft_flatfield f;
  ft_err reason;
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 1, 0, &reason) == 0);
  load_calibration(&f, cal);
  CHECK(ft_flatfield_calibration_done(&f, &reason) == -1);
  CHECK(strcmp(reason.message, "calibration: 245 dark / 4 white lines") == 0);
  free(cal);
}

static void test_the_sums_become_dark_and_gain_once_calibration_is_done(void) {
  uint16_t* cal = synth_cal_with_lit_rise_and_half_lit_fall(40, 185, 0);
  ft_flatfield f;
  ft_err reason;
  uint8_t line[240];
  memset(line, 0, sizeof line);
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 1, 0, &reason) == 0);
  CHECK(f.dark == NULL && f.gain == NULL && f.corrected_line == NULL);
  CHECK(f.dark_sums != NULL && f.white_sums != NULL && f.held_line != NULL);
  float* sums_region = f.dark_sums;
  load_calibration(&f, cal);
  CHECK(ft_flatfield_calibration_done(&f, &reason) == 0);
  CHECK(f.dark_sums == NULL && f.white_sums == NULL && f.held_line == NULL);
  CHECK(f.dark == sums_region && f.gain != NULL && f.corrected_line != NULL);
  CHECK(ft_flatfield_calibration_line(&f, line, 240, &reason) == -1);
  CHECK(strcmp(reason.message, "calibration: already done") == 0);
  CHECK(ft_flatfield_calibration_done(&f, &reason) == -1);
  CHECK(strcmp(reason.message, "calibration: already done") == 0);
  free(cal);
}

static void test_calibration_line_of_a_wrong_length_is_refused(void) {
  ft_flatfield f;
  ft_err reason;
  uint8_t line[240];
  memset(line, 0, sizeof line);
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 1, 0, &reason) == 0);
  CHECK(ft_flatfield_calibration_line(&f, line, 238, &reason) == -1);
}

static void test_calibration_line_past_256_is_refused(void) {
  ft_flatfield f;
  ft_err reason;
  uint8_t line[240];
  memset(line, 0, sizeof line);
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 1, 0, &reason) == 0);
  for(uint32_t l = 0; l < FT_FLATFIELD_CALIBRATION_LINES_MAX; l++) {
    CHECK(ft_flatfield_calibration_line(&f, line, 240, &reason) == 0);
  }
  CHECK(ft_flatfield_calibration_line(&f, line, 240, &reason) == -1);
  CHECK(strstr(reason.message, "over 256 lines") != NULL);
}

static void test_too_small_core_or_a_bad_bin_is_refused(void) {
  ft_flatfield f;
  ft_err reason;
  CHECK(ft_flatfield_init(&f, g_core, 100, g_ring, sizeof g_ring, 40, 1, 0,
                          &reason) == -1);
  CHECK(ft_flatfield_init(&f, MEMORY, 40, 5, 0, &reason) == -1);
}

static void test_ring_too_small_or_missing_is_refused(void) {
  ft_flatfield f;
  ft_err reason;
  CHECK(ft_flatfield_init(&f, g_core, sizeof g_core, g_ring, 100, 40, 1, 0,
                          &reason) == -1);
  CHECK(ft_flatfield_init(&f, g_core, sizeof g_core, NULL, 0, 40, 1, 0,
                          &reason) == -1);
}

static void test_bytes_are_0_for_a_bad_bin_or_width(void) {
  CHECK(ft_flatfield_core_bytes(40, 5) == 0);
  CHECK(ft_flatfield_ring_bytes(40, 5) == 0);
  CHECK(ft_flatfield_core_bytes(10000, 1) <= FT_FLATFIELD_CORE_BYTES_MAX);
  CHECK(ft_flatfield_ring_bytes(10000, 1) == FT_FLATFIELD_RING_BYTES_MAX);
  CHECK(ft_flatfield_ring_bytes(10001, 1) == 0);
  CHECK(ft_flatfield_core_bytes(0, 1) == 0);
  CHECK(ft_flatfield_ring_bytes(0, 1) == 0);
}

static void test_bin_2_needs_half_the_ring_of_bin_1(void) {
  CHECK(ft_flatfield_ring_bytes(3225, 2) == (size_t)3 * 6 * 3225 * 2);
}

static void test_flatfield_keeps_as_many_faulty_pixels_as_ft_calib(void) {
  CHECK(FT_FLATFIELD_FAULTY_PIXELS_PER_CHANNEL_MAX ==
        FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
}

static void print_ram_of_a_26_mm_frame_window(void) {
  printf(
    "test_flatfield: state %zu B; 6449 px bin 1: core %zu + ring %zu B;"
    " 3225 px bin 2: core %zu + ring %zu B\n",
    sizeof(ft_flatfield), ft_flatfield_core_bytes(6449, 1),
    ft_flatfield_ring_bytes(6449, 1), ft_flatfield_core_bytes(3225, 2),
    ft_flatfield_ring_bytes(3225, 2));
}

int main(int argc, char** argv) {
  uint16_t* cal = synth_cal_with_lit_rise_and_half_lit_fall(40, 185, 0);
  check_flatfield_matches_split_calibration(cal, 250, 40, 1);
  free(cal);
  cal = synth_cal_with_lit_rise_and_half_lit_fall(40, 120, 244);
  check_flatfield_matches_split_calibration(cal, 250, 40, 2);
  free(cal);
  test_too_few_white_lines_are_refused_with_the_counts();
  test_the_sums_become_dark_and_gain_once_calibration_is_done();
  test_calibration_line_of_a_wrong_length_is_refused();
  test_too_small_core_or_a_bad_bin_is_refused();
  test_ring_too_small_or_missing_is_refused();
  test_bytes_are_0_for_a_bad_bin_or_width();
  test_bin_2_needs_half_the_ring_of_bin_1();
  check_flatfield_matches_stream_within_1_dn(1);
  check_flatfield_matches_stream_within_1_dn(2);
  check_flatfield_matches_stream_within_1_dn(3);
  check_flatfield_matches_stream_within_1_dn(12);
  print_ram_of_a_26_mm_frame_window();
  test_lines_20_dn_above_dark_are_not_white_before_a_lit_line();
  test_calibration_line_past_256_is_refused();
  test_flatfield_keeps_as_many_faulty_pixels_as_ft_calib();
  if(argc > 1) check_every_real_cal_in_list(argv[1]);
  return TEST_DONE();
}
