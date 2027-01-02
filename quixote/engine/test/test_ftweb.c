/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dng.h"
#include "ft_dng_stream.h"
#include "ft_endian.h"
#include "ft_frame_print.h"
#include "ftweb.h"
#include "test/ftest.h"

#define PIXELS_PER_LINE 666
#define SAMPLES_PER_LINE (PIXELS_PER_LINE * 3)
#define LINES 2480
#define CALIBRATION_LINES 250
#define CALIBRATION_DARK_LINES 200
#define DARK 400
#define WHITE 14000
#define COLOUR_ROWS_APART 2

#define HOLDER_FROM_ROW 1780
#define HOLDER_BAR_EVERY_ROWS 50
#define HOLDER_BAR_ROWS 30
#define HOLDER_LIGHT 0.0015
#define OPEN_BEAM_LIGHT 1.04

#define BAR_LONG_EDGE 300

static const char HOLDERS[] =
  "{\"plain\":{\"label\":\"plain\",\"ppi\":525,\"end_mm\":232,"
  "\"width_mm\":32}}";
static const char PREVIEW_HEADER[] = "px=666\nx=2\nbin=12\nholder=plain\n";

static double get_light(int row, int channel) {
  const double base_density[3] = {0.21, 0.40, 0.60};
  const double dye_per_exposure[3] = {0.7, 1.0, 1.3};
  if(row < HOLDER_FROM_ROW) {
    double exposure = 1.2 * row / HOLDER_FROM_ROW;
    return pow(10,
               -base_density[channel] - exposure * dye_per_exposure[channel]);
  }
  bool is_bar =
    (row - HOLDER_FROM_ROW) % HOLDER_BAR_EVERY_ROWS < HOLDER_BAR_ROWS;
  return is_bar ? HOLDER_LIGHT : OPEN_BEAM_LIGHT;
}

static void fill_lines(uint16_t* lines) {
  for(int line = 0; line < LINES; line++) {
    uint16_t value[3];
    for(int channel = 0; channel < 3; channel++) {
      int row = line - (COLOUR_ROWS_APART - channel);
      double light = get_light(row < 0 ? 0 : row, channel);
      value[channel] = (uint16_t)lround(DARK + light * (WHITE - DARK));
    }
    for(int sample = 0; sample < SAMPLES_PER_LINE; sample++)
      lines[line * SAMPLES_PER_LINE + sample] = value[sample % 3];
  }
}

static ftw* scan_a_strip_in_a_holder_with_bars(void) {
  size_t calibration_samples = CALIBRATION_LINES * SAMPLES_PER_LINE;
  size_t samples = LINES * SAMPLES_PER_LINE;
  uint16_t* calibration = malloc(calibration_samples * 2);
  uint16_t* lines = malloc(samples * 2);
  for(size_t i = 0; i < calibration_samples; i++) {
    calibration[i] =
      i < CALIBRATION_DARK_LINES * SAMPLES_PER_LINE ? DARK : WHITE;
  }
  fill_lines(lines);
  ftw* engine = ftw_new();
  CHECK(ftw_holders_load(engine, HOLDERS, strlen(HOLDERS)) == 0);
  CHECK(ftw_print_new(engine, "kodak-portra-400") == 0);
  CHECK(ftw_stream_begin(engine, calibration, calibration_samples * 2, NULL, 0,
                         PREVIEW_HEADER, strlen(PREVIEW_HEADER), "plain", 5, 0,
                         1) == 0);
  CHECK(ftw_stream_feed(engine, lines, samples * 2) >= 0);
  CHECK(ftw_stream_end(engine) == 0);
  free(calibration);
  free(lines);
  return engine;
}

static uint8_t* print_the_strip(ftw* engine, size_t* length) {
  int across, along;
  CHECK(ftw_strip_print(engine, BAR_LONG_EDGE, &across, &along) >= 0);
  *length = ftw_out_len(engine);
  uint8_t* bar = malloc(*length);
  memcpy(bar, ftw_out(engine), *length);
  return bar;
}

static uint8_t* shrink_then_round_as_strip_dngs_were(const ft_image* preview,
                                                     size_t* length) {
  ft_err error;
  ft_image small;
  ft_dng_stream dng;
  ft_init_image(&small);
  CHECK(ft_make_print_proxy(preview, &small, &error) == 0);
  CHECK(small.height == 512);
  ft_dng_stream_info info = {
    small.width, small.height, 108,
    "",          "",           FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
    NULL};
  CHECK(ft_dng_stream_init(&dng, &info, &error) == 0);
  size_t header = ft_dng_stream_header_length(&dng);
  size_t samples = (size_t)small.width * small.height * 3;
  *length = header + samples * 2;
  uint8_t* file = malloc(*length);
  ft_dng_stream_read_header(&dng, 0, file, (uint32_t)header);
  for(size_t i = 0; i < samples; i++) {
    ft_write_little_endian16(file + header + 2 * i,
                             ft_quantise_dng_sample(small.pixels[i]));
  }
  ft_free_image(&small);
  return file;
}

static int get_most_levels_off(const uint8_t* bar, const uint8_t* other,
                               size_t length) {
  int most = 0;
  for(size_t i = 0; i < length; i++) {
    int off = abs(bar[i] - other[i]);
    if(off > most) most = off;
  }
  return most;
}

static void test_a_first_review_matches_a_strip_dng_from_before_previews(void) {
  ftw* engine = scan_a_strip_in_a_holder_with_bars();
  size_t first_length, reopened_length, strip_dng_length;
  uint8_t* first = print_the_strip(engine, &first_length);

  ft_err error;
  ft_image preview;
  ft_init_image(&preview);
  CHECK(ftw_preview_dng(engine, NULL, 0, NULL, 0) == 0);
  CHECK(ft_parse_dng(ftw_out(engine), ftw_out_len(engine), &preview, &error) ==
        0);
  uint8_t* strip_dng =
    shrink_then_round_as_strip_dngs_were(&preview, &strip_dng_length);
  CHECK(ftw_preview_load(engine, strip_dng, strip_dng_length) == 0);
  uint8_t* reopened = print_the_strip(engine, &reopened_length);

  CHECK(first_length == reopened_length);
  int levels_off = get_most_levels_off(first, reopened, first_length);
  if(levels_off > 1) printf("%d levels off\n", levels_off);
  CHECK(levels_off <= 1);
  free(first);
  free(reopened);
  free(strip_dng);
  ft_free_image(&preview);
  ftw_free(engine);
}

static void test_a_first_frame_below_1_or_absurd_is_refused(void) {
  uint16_t calibration[3 * 4] = {0};
  ftw* engine = ftw_new();
  CHECK(ftw_holders_load(engine, HOLDERS, strlen(HOLDERS)) == 0);
  CHECK(ftw_stream_begin(engine, calibration, sizeof calibration, NULL, 0,
                         PREVIEW_HEADER, strlen(PREVIEW_HEADER), "plain", 5, 0,
                         0) == -1);
  CHECK(strstr(ftw_error(engine), "first frame") != NULL);
  CHECK(ftw_stream_begin(engine, calibration, sizeof calibration, NULL, 0,
                         PREVIEW_HEADER, strlen(PREVIEW_HEADER), "plain", 5, 0,
                         -5) == -1);
  CHECK(ftw_stream_begin(engine, calibration, sizeof calibration, NULL, 0,
                         PREVIEW_HEADER, strlen(PREVIEW_HEADER), "plain", 5, 0,
                         100000) == -1);
  ftw_free(engine);
}

int main(void) {
  test_a_first_frame_below_1_or_absurd_is_refused();
  test_a_first_review_matches_a_strip_dng_from_before_previews();
  return TEST_DONE();
}
