/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_flat.h"
#include "test/ftest.h"

#define PIXELS 4
#define DARK_LINES 12
#define WHITE_LINES 12
#define DARK_LEVEL 1000
#define WHITE_LEVEL 13000

static uint16_t* make_calibration(void) {
  size_t values = (size_t)(DARK_LINES + WHITE_LINES) * PIXELS * 3;
  uint16_t* calibration = malloc(values * sizeof *calibration);
  for(size_t i = 0; i < values; i++) {
    size_t line = i / (PIXELS * 3);
    calibration[i] = line < DARK_LINES ? DARK_LEVEL : WHITE_LEVEL;
  }
  return calibration;
}

static void test_meta_gives_the_line_geometry(void) {
  static const char META[] = "px=640\nx=12\nbin=2\n";
  qx_flat flat = {0};
  qx_flat_read_meta(&flat, META, strlen(META));
  CHECK(flat.pixels_per_line == 640);
  CHECK(flat.first_pixel == 12);
  CHECK(flat.bin == 2);
}

static void test_white_reads_as_one_and_dark_as_zero(void) {
  qx_flat flat = {0};
  uint16_t* calibration = make_calibration();
  uint16_t raw[2 * PIXELS * 3];
  float transmittance[2 * PIXELS * 3];
  ft_err error = {""};
  flat.pixels_per_line = PIXELS;
  flat.first_pixel = -1;
  flat.bin = 1;
  CHECK(qx_flat_begin(&flat, calibration, DARK_LINES + WHITE_LINES, NULL, 0,
                      &error) == 0);
  for(size_t i = 0; i < PIXELS * 3; i++) {
    raw[i] = WHITE_LEVEL;
    raw[PIXELS * 3 + i] = DARK_LEVEL;
  }
  CHECK(qx_flat_flatten_lines(&flat, raw, 2, transmittance) == 0);
  CHECK_NEAR(transmittance[0], 1.0, 1e-4);
  CHECK_NEAR(transmittance[PIXELS * 3], 0.0, 1e-4);
  qx_flat_free(&flat);
  free(calibration);
}

static void test_too_few_calibration_lines_is_refused_with_the_reason(void) {
  qx_flat flat = {0};
  uint16_t* calibration = make_calibration();
  ft_err error = {""};
  flat.pixels_per_line = PIXELS;
  CHECK(qx_flat_begin(&flat, calibration, 4, NULL, 0, &error) == -1);
  CHECK(strncmp(error.message, "calibration:", 12) == 0);
  CHECK(flat.dark_line == NULL && flat.white_line == NULL);
  free(calibration);
}

static void test_defects_join_the_faulty_pixels_of_their_channels(void) {
  qx_flat flat = {0};
  ft_defects defects;
  memset(&defects, 0, sizeof defects);
  defects.count = 1;
  defects.ccd_pixel[0] = 77;
  defects.channel_bits[0] = FT_DEFECT_RED | FT_DEFECT_BLUE;
  CHECK(qx_flat_add_defects(&flat, &defects, NULL) == 0);
  CHECK(flat.faulty.count_per_channel[0] == 1);
  CHECK(flat.faulty.count_per_channel[1] == 0);
  CHECK(flat.faulty.count_per_channel[2] == 1);
  CHECK(flat.faulty.ccd_pixels[2][0] == 77);
  CHECK(qx_flat_add_defects(&flat, NULL, NULL) == 0);
}

static void test_a_full_channel_refuses_more_defects(void) {
  qx_flat flat = {0};
  ft_defects defects;
  ft_err error = {""};
  memset(&defects, 0, sizeof defects);
  defects.count = 1;
  defects.channel_bits[0] = FT_DEFECT_GREEN;
  flat.faulty.count_per_channel[1] = FT_FAULTY_PIXELS_PER_CHANNEL_MAX;
  CHECK(qx_flat_add_defects(&flat, &defects, &error) == -1);
  CHECK(strcmp(error.message, "too many faulty pixels in a channel") == 0);
}

static void test_freeing_twice_is_safe(void) {
  qx_flat flat = {0};
  qx_flat_free(&flat);
  qx_flat_free(&flat);
  CHECK(flat.dark_line == NULL);
}

int main(void) {
  test_meta_gives_the_line_geometry();
  test_white_reads_as_one_and_dark_as_zero();
  test_too_few_calibration_lines_is_refused_with_the_reason();
  test_defects_join_the_faulty_pixels_of_their_channels();
  test_a_full_channel_refuses_more_defects();
  test_freeing_twice_is_safe();
  return TEST_DONE();
}
