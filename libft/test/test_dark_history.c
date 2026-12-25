/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dark_history.h"
#include "test/ftest.h"

#define SCANNER "AB12345678"
#define PIXELS 600
#define LINES 250
#define DARK_LINES 190
#define FIRST_PIXEL 1
#define SAMPLES (PIXELS * 3)
#define GREEN 1
#define SICK 300
#define SICK_CCD_PIXEL (SICK + FIRST_PIXEL + 143)
#define USUAL_LEVEL 270

static uint16_t g_calibration[LINES * SAMPLES];
static uint8_t g_bytes[FT_DARK_HISTORY_BYTES_MAX + 1];
static ft_dark_lines g_dark;
static ft_dark_workspace g_workspace;
static ft_dark_history g_history;
static ft_dark_history g_read;
static ft_faulty_list g_listed;
static uint32_t g_random;
static uint32_t g_task;
static ft_err g_error;

static uint32_t get_random(uint32_t below) {
  g_random = g_random * 1664525u + 1013904223u;
  return (g_random >> 8) % below;
}

static uint16_t* sample(uint32_t line, uint32_t pixel, uint32_t channel) {
  return &g_calibration[line * SAMPLES + pixel * 3 + channel];
}

static void make_healthy_calibration(void) {
  for(uint32_t line = 0; line < LINES; line++) {
    uint32_t light = line < DARK_LINES ? 0 : (line - DARK_LINES + 1) * 900;
    for(uint32_t column = 0; column < SAMPLES; column++) {
      g_calibration[line * SAMPLES + column] =
        (uint16_t)(USUAL_LEVEL + column % 7 + get_random(5) + light);
    }
  }
}

static void raise(uint32_t pixel, uint32_t channel, uint32_t by) {
  for(uint32_t line = 0; line < LINES; line++) {
    *sample(line, pixel, channel) =
      (uint16_t)(*sample(line, pixel, channel) + by);
  }
}

static void flicker(uint32_t pixel, uint32_t channel, uint32_t by) {
  for(uint32_t line = 0; line < LINES; line++) {
    if(line / 6 % 2 == 0) {
      *sample(line, pixel, channel) =
        (uint16_t)(*sample(line, pixel, channel) + by);
    }
  }
}

static void begin(void) {
  g_random = 1;
  g_task = 0;
  ft_begin_dark_history(&g_history, SCANNER);
  memset(&g_listed, 0, sizeof g_listed);
}

static void measure(void) {
  CHECK(ft_measure_dark_lines(&g_dark, &g_workspace, g_calibration, LINES,
                              PIXELS, FIRST_PIXEL, &g_error) == 0);
  g_task++;
  g_dark.scan.boot = 7;
  g_dark.scan.task = g_task;
  g_dark.scan.crop_or_0_for_the_window = 0;
  g_dark.scanners_own = (ft_faulty_pixels){{{0}}, {0}};
  g_dark.repaired_in_the_scan = g_dark.scanners_own;
  g_dark.is_stock_line_time = true;
}

static bool remember(void) {
  return ft_remember_dark_lines(&g_history, &g_dark, &g_workspace, &g_listed);
}

static bool scan(void) {
  measure();
  return remember();
}

static ft_defects suggest(void) {
  ft_defects suggested;
  ft_suggest_faulty_pixels(&g_history, &g_listed, &suggested);
  return suggested;
}

static bool is_only_the_sick_pixel_suggested(void) {
  ft_defects suggested = suggest();
  return suggested.count == 1 &&
         suggested.ccd_pixel[0] == SICK_CCD_PIXEL &&
         suggested.channel_bits[0] == FT_DEFECT_GREEN;
}

static void scan_with_a_raised_pixel(uint32_t by) {
  make_healthy_calibration();
  raise(SICK, GREEN, by);
  scan();
}

static void test_healthy_calibrations_suggest_nothing(void) {
  begin();
  for(int count = 0; count < 6; count++) scan_with_a_raised_pixel(0);
  CHECK(suggest().count == 0);
  CHECK(g_history.first_level[GREEN][FIRST_PIXEL + 7] == FT_DARK_LEVEL_UNKNOWN);
  CHECK(g_history.first_level[GREEN][FIRST_PIXEL + 8] != FT_DARK_LEVEL_UNKNOWN);
}

static void test_a_flickering_pixel_is_suggested_after_two_sightings(void) {
  begin();
  make_healthy_calibration();
  flicker(SICK, GREEN, 16);
  scan();
  CHECK(suggest().count == 0);
  make_healthy_calibration();
  scan();
  CHECK(suggest().count == 0);
  make_healthy_calibration();
  flicker(SICK, GREEN, 16);
  scan();
  CHECK(is_only_the_sick_pixel_suggested());
}

static void test_one_line_spikes_never_count(void) {
  begin();
  for(int count = 0; count < 5; count++) {
    make_healthy_calibration();
    for(uint32_t line = 10; line < DARK_LINES; line += 20) {
      *sample(line, SICK, GREEN) = 60000;
    }
    scan();
  }
  CHECK(suggest().count == 0);
  CHECK(g_history.stray_count == 0);
}

static void test_a_level_that_changed_is_seen_twice_and_suggested(void) {
  begin();
  scan_with_a_raised_pixel(0);
  scan_with_a_raised_pixel(28);
  CHECK(suggest().count == 0);
  scan_with_a_raised_pixel(28);
  CHECK(is_only_the_sick_pixel_suggested());
}

static void test_a_level_change_of_ten_is_not_yet_a_sighting(void) {
  begin();
  scan_with_a_raised_pixel(0);
  for(int count = 0; count < 4; count++) scan_with_a_raised_pixel(9);
  CHECK(suggest().count == 0);
}

static void test_a_level_steadily_high_from_the_start_is_healthy(void) {
  begin();
  for(int count = 0; count < 4; count++) scan_with_a_raised_pixel(200);
  CHECK(suggest().count == 0);
}

static void test_the_whole_ccd_getting_warmer_is_not_a_fault(void) {
  begin();
  for(uint32_t scans = 0; scans < 4; scans++) {
    make_healthy_calibration();
    for(uint32_t pixel = 20; pixel < PIXELS - 20; pixel += 12) {
      raise(pixel, GREEN, 60 + scans * 18);
    }
    for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
      raise(pixel, GREEN, scans * 40);
    }
    scan();
  }
  CHECK(suggest().count == 0);
}

static void test_another_line_time_is_not_compared_but_flicker_counts(void) {
  begin();
  scan_with_a_raised_pixel(0);
  for(int count = 0; count < 3; count++) {
    make_healthy_calibration();
    raise(SICK, GREEN, 60);
    measure();
    g_dark.is_stock_line_time = false;
    CHECK(remember() == false);
  }
  CHECK(suggest().count == 0);
  scan_with_a_raised_pixel(0);
  CHECK(suggest().count == 0);
  for(int count = 0; count < 2; count++) {
    make_healthy_calibration();
    flicker(SICK, GREEN, 16);
    measure();
    g_dark.is_stock_line_time = false;
    CHECK(remember());
  }
  CHECK(is_only_the_sick_pixel_suggested());
}

static void list_pixel(ft_defects* defects) {
  defects->count = 1;
  defects->ccd_pixel[0] = SICK_CCD_PIXEL;
  defects->channel_bits[0] = FT_DEFECT_GREEN;
}

static void test_a_pixel_already_listed_is_not_suggested(void) {
  begin();
  scan_with_a_raised_pixel(0);
  scan_with_a_raised_pixel(28);
  scan_with_a_raised_pixel(28);
  CHECK(suggest().count == 1);
  list_pixel(&g_listed.added);
  CHECK(suggest().count == 0);
  memset(&g_listed, 0, sizeof g_listed);
  list_pixel(&g_listed.ignored);
  CHECK(suggest().count == 0);
  memset(&g_listed, 0, sizeof g_listed);
  make_healthy_calibration();
  measure();
  g_dark.scanners_own.count_per_channel[GREEN] = 1;
  g_dark.scanners_own.ccd_pixels[GREEN][0] = SICK_CCD_PIXEL;
  CHECK(remember());
  CHECK(suggest().count == 0);
}

static void test_one_calibration_is_counted_once(void) {
  begin();
  make_healthy_calibration();
  flicker(SICK, GREEN, 16);
  measure();
  CHECK(remember());
  CHECK(remember() == false);
  CHECK(suggest().count == 0);
}

static void test_the_window_comes_after_the_focus_crops_of_its_task(void) {
  begin();
  make_healthy_calibration();
  flicker(SICK, GREEN, 16);
  measure();
  g_dark.scan.crop_or_0_for_the_window = 1;
  CHECK(remember());
  g_dark.scan.crop_or_0_for_the_window = 0;
  CHECK(remember());
  CHECK(is_only_the_sick_pixel_suggested());
}

static void test_a_calibration_wrong_all_over_is_not_believed(void) {
  begin();
  scan_with_a_raised_pixel(0);
  make_healthy_calibration();
  for(uint32_t pixel = 20; pixel < PIXELS - 20; pixel += 3) {
    raise(pixel, GREEN, 80);
  }
  CHECK(scan() == false);
}

static void test_the_same_levels_again_change_nothing(void) {
  begin();
  scan_with_a_raised_pixel(0);
  g_random = 1;
  make_healthy_calibration();
  CHECK(scan() == false);
}

static void test_too_few_dark_lines_or_a_wrong_window_are_refused(void) {
  make_healthy_calibration();
  CHECK(ft_measure_dark_lines(&g_dark, &g_workspace,
                              g_calibration + 150 * SAMPLES, 100, PIXELS, 0,
                              &g_error) == -1);
  CHECK(g_dark.has_levels == false);
  CHECK(ft_measure_dark_lines(&g_dark, &g_workspace, g_calibration, 0, PIXELS,
                              0, &g_error) == -1);
  CHECK(ft_measure_dark_lines(&g_dark, &g_workspace, g_calibration, LINES,
                              PIXELS, 7500, &g_error) == -1);
  CHECK(ft_measure_dark_lines(&g_dark, &g_workspace, g_calibration, LINES, 10,
                              0, &g_error) == -1);
}

static void test_nothing_measured_remembers_only_the_scanners_table(void) {
  begin();
  make_healthy_calibration();
  measure();
  g_dark.has_levels = false;
  CHECK(remember() == false);
  g_dark.scanners_own.count_per_channel[0] = 1;
  g_dark.scanners_own.ccd_pixels[0][0] = 1884;
  CHECK(remember());
  CHECK(remember() == false);
  CHECK(g_history.scanners_own.ccd_pixels[0][0] == 1884);
}

static size_t write_history(void) {
  size_t length = 0;
  CHECK(ft_write_dark_history(&g_history, g_bytes, &length, &g_error) == 0);
  CHECK(length <= FT_DARK_HISTORY_BYTES_MAX);
  return length;
}

static void test_a_history_is_read_back_as_it_was_written(void) {
  begin();
  scan_with_a_raised_pixel(0);
  scan_with_a_raised_pixel(2000);
  g_history.scanners_own.count_per_channel[2] = 2;
  g_history.scanners_own.ccd_pixels[2][0] = 127;
  g_history.scanners_own.ccd_pixels[2][1] = 6786;
  size_t length = write_history();
  CHECK(ft_is_dark_history(g_bytes, length));
  CHECK(ft_read_dark_history(&g_read, g_bytes, length, &g_error) == 0);
  CHECK(strcmp(g_read.scanner_id_or_zeros, SCANNER) == 0);
  CHECK(g_read.last_sighting.task == 2 && g_read.last_sighting.boot == 7);
  CHECK(g_read.stray_count == g_history.stray_count);
  CHECK(memcmp(g_read.first_level, g_history.first_level,
               sizeof g_read.first_level) == 0);
  CHECK(g_read.scanners_own.ccd_pixels[2][1] == 6786);
}

static void test_a_damaged_history_is_refused(void) {
  begin();
  scan_with_a_raised_pixel(0);
  size_t length = write_history();
  for(size_t cut = 0; cut < length; cut += 1 + cut / 40) {
    CHECK(ft_read_dark_history(&g_read, g_bytes, cut, &g_error) == -1);
  }
  g_bytes[0] ^= 1;
  CHECK(ft_is_dark_history(g_bytes, length) == false);
  CHECK(ft_read_dark_history(&g_read, g_bytes, length, &g_error) == -1);
  g_bytes[0] ^= 1;
  CHECK(ft_is_dark_history(g_bytes, sizeof g_bytes) == false);
  for(int count = 0; count < 3000; count++) {
    uint32_t at = 4 + get_random((uint32_t)length - 4);
    uint8_t before = g_bytes[at];
    g_bytes[at] = (uint8_t)get_random(256);
    if(ft_read_dark_history(&g_read, g_bytes, length, &g_error) == 0) {
      CHECK(g_read.stray_count <= FT_DARK_STRAYS_MAX);
    }
    g_bytes[at] = before;
  }
}

static void test_the_wildest_levels_still_fit_the_record(void) {
  begin();
  for(uint32_t channel = 0; channel < 3; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      g_history.first_level[channel][pixel] =
        (int16_t)((int32_t)get_random(16383) - 8191);
    }
  }
  size_t length = 0;
  int32_t written =
    ft_write_dark_history(&g_history, g_bytes, &length, &g_error);
  CHECK(written == -1 || length <= FT_DARK_HISTORY_BYTES_MAX);
  for(uint32_t channel = 0; channel < 3; channel++) {
    for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
      g_history.first_level[channel][pixel] =
        (int16_t)((int32_t)get_random(61) - 30);
    }
  }
  g_history.stray_count = FT_DARK_STRAYS_MAX;
  length = write_history();
  CHECK(ft_read_dark_history(&g_read, g_bytes, length, &g_error) == 0);
  for(uint32_t pixel = 0; pixel < FT_CCD_PIXELS_READ; pixel++) {
    CHECK(abs(g_read.first_level[0][pixel] - g_history.first_level[0][pixel]) <=
          4);
  }
}

#define CUT_PIXELS 21
#define CUT_SAMPLES (CUT_PIXELS * 3)
#define CUT_LINES 48
#define CUT_AT 100
#define CUT_HEALTHY_AT_EACH_SIDE 6

static uint32_t get_healthy_pixel_of_the_cut(uint32_t pixel) {
  uint32_t healthy = pixel % (2 * CUT_HEALTHY_AT_EACH_SIDE);
  return healthy < CUT_HEALTHY_AT_EACH_SIDE
           ? healthy
           : CUT_PIXELS - 1 - (healthy - CUT_HEALTHY_AT_EACH_SIDE);
}

static void fill_the_line_with_the_cut(uint32_t line,
                                       const uint16_t cut[CUT_SAMPLES]) {
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
    bool is_in_the_cut = pixel >= CUT_AT && pixel < CUT_AT + CUT_PIXELS;
    uint32_t of_the_cut =
      is_in_the_cut ? pixel - CUT_AT : get_healthy_pixel_of_the_cut(pixel);
    for(uint32_t channel = 0; channel < 3; channel++) {
      *sample(line, pixel, channel) = cut[of_the_cut * 3 + channel];
    }
  }
}

static void read_cut_into_the_calibration(FILE* file) {
  unsigned lowest[CUT_SAMPLES];
  for(int column = 0; column < CUT_SAMPLES; column++) {
    CHECK(fscanf(file, "%u", &lowest[column]) == 1);
  }
  for(uint32_t line = 0; line < CUT_LINES; line++) {
    uint16_t cut[CUT_SAMPLES];
    for(uint32_t column = 0; column < CUT_SAMPLES; column++) {
      unsigned above;
      CHECK(fscanf(file, "%2x", &above) == 1);
      cut[column] = (uint16_t)(lowest[column] + above);
    }
    fill_the_line_with_the_cut(line, cut);
  }
}

static void test_the_recorded_faulty_pixels_are_suggested(void) {
  begin();
  FILE* file = fopen("test/dark_lines_recorded.txt", "r");
  CHECK(file != NULL);
  unsigned calibration;
  unsigned first_ccd_pixel;
  uint32_t cuts = 0;
  while(fscanf(file, " calibration %u pixel %u", &calibration,
               &first_ccd_pixel) == 2) {
    read_cut_into_the_calibration(file);
    cuts++;
    CHECK(ft_measure_dark_lines(&g_dark, &g_workspace, g_calibration, CUT_LINES,
                                PIXELS, first_ccd_pixel - 143 - CUT_AT,
                                &g_error) == 0);
    g_dark.scan.boot = 1;
    g_dark.scan.task = calibration;
    g_dark.scan.crop_or_0_for_the_window = cuts;
    memset(&g_dark.scanners_own, 0, sizeof g_dark.scanners_own);
    g_dark.is_stock_line_time = true;
    remember();
  }
  fclose(file);
  CHECK(cuts == 12);
  ft_defects suggested = suggest();
  CHECK(suggested.count == 3);
  static const int32_t faulty[] = {2709, 4630, 5676};
  for(int index = 0; index < 3; index++) {
    CHECK(suggested.ccd_pixel[index] == faulty[index]);
    CHECK(suggested.channel_bits[index] == FT_DEFECT_GREEN);
  }
}

int main(void) {
  test_healthy_calibrations_suggest_nothing();
  test_a_flickering_pixel_is_suggested_after_two_sightings();
  test_one_line_spikes_never_count();
  test_a_level_that_changed_is_seen_twice_and_suggested();
  test_a_level_change_of_ten_is_not_yet_a_sighting();
  test_a_level_steadily_high_from_the_start_is_healthy();
  test_the_whole_ccd_getting_warmer_is_not_a_fault();
  test_another_line_time_is_not_compared_but_flicker_counts();
  test_a_pixel_already_listed_is_not_suggested();
  test_one_calibration_is_counted_once();
  test_the_window_comes_after_the_focus_crops_of_its_task();
  test_a_calibration_wrong_all_over_is_not_believed();
  test_the_same_levels_again_change_nothing();
  test_too_few_dark_lines_or_a_wrong_window_are_refused();
  test_nothing_measured_remembers_only_the_scanners_table();
  test_a_history_is_read_back_as_it_was_written();
  test_a_damaged_history_is_refused();
  test_the_wildest_levels_still_fit_the_record();
  test_the_recorded_faulty_pixels_are_suggested();
  return TEST_DONE();
}
