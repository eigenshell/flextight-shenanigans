/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_dmax_cal.h"
#include "ft_dmax_text.h"
#include "ft_geom.h"
#include "test/ftest.h"

#define LINES 250
#define PIXELS 50
#define DARK_LINES 200
#define WHITE_LINES 40
#define MEASURED_CCD_READ_NOISE_DN 3
#define LAMP_OFF_LIT_PIXELS 4
#define LAMP_OFF_LIGHT_DN 400

static uint16_t burst[LINES * PIXELS * 3];
static const double span[3] = {3000, 1800, 2000};
static const int32_t noise[3] = {MEASURED_CCD_READ_NOISE_DN,
                                 MEASURED_CCD_READ_NOISE_DN,
                                 MEASURED_CCD_READ_NOISE_DN};

static int32_t get_fixed_pattern_black_dn(uint32_t pixel, uint32_t channel) {
  return 300 + (int32_t)(pixel % 7) * 5 + (int32_t)channel * 10;
}

static int32_t get_checkerboard_sign(uint32_t line, uint32_t pixel) {
  return (line + pixel) % 2 == 0 ? 1 : -1;
}

static int32_t get_whole_line_drift_dn(uint32_t line) {
  return (int32_t)(line % 5) - 2;
}

static double get_sigma_of_checkerboard_noise(void) {
  return MEASURED_CCD_READ_NOISE_DN * sqrt(DARK_LINES / (DARK_LINES - 1.0));
}

static void make_burst_with_lamp_off_tail(const double span_dn[3],
                                          const int32_t noise_dn[3]) {
  for(uint32_t line = 0; line < LINES; line++) {
    for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
      for(uint32_t channel = 0; channel < 3; channel++) {
        int32_t value = get_fixed_pattern_black_dn(pixel, channel);
        if(line < DARK_LINES) {
          int32_t sign = get_checkerboard_sign(line, pixel);
          value += sign * noise_dn[channel] + get_whole_line_drift_dn(line);
        } else if(line < DARK_LINES + WHITE_LINES) {
          value += (int32_t)span_dn[channel];
        } else if(pixel < LAMP_OFF_LIT_PIXELS) {
          value += LAMP_OFF_LIGHT_DN;
        }
        burst[(line * PIXELS + pixel) * 3 + channel] = (uint16_t)value;
      }
    }
  }
}

static ft_dmax_measure measure_clean_burst(void) {
  ft_dmax_measure m;
  ft_err e;
  make_burst_with_lamp_off_tail(span, noise);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == 0);
  return m;
}

static void test_dmax_is_log10_of_span_over_sigma_without_the_lamp_off_tail(
  void) {
  double sigma = get_sigma_of_checkerboard_noise();
  ft_dmax_measure m = measure_clean_burst();
  CHECK(m.optical_scale_ppi == 6300);
  CHECK(m.dark_lines == DARK_LINES && m.white_lines == WHITE_LINES);
  CHECK(m.taken_text_or_empty[0] == '\0');
  for(uint32_t channel = 0; channel < 3; channel++) {
    double black = 0;
    for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
      black += get_fixed_pattern_black_dn(pixel, channel);
    }
    CHECK_NEAR(m.mean_dark_dn[channel], black / PIXELS, 1e-9);
    CHECK_NEAR(m.mean_white_minus_dark_dn[channel], span[channel], 1e-9);
    CHECK_NEAR(m.read_noise_sigma_dn[channel], sigma, 1e-9);
    CHECK_NEAR(m.dmax[channel], log10(span[channel] / sigma), 1e-12);
  }
}

static void test_twice_the_lamp_raises_dmax_by_log10_2_at_the_same_sigma(void) {
  const double doubled[3] = {6000, 3600, 4000};
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_measure brighter;
  ft_err e;
  make_burst_with_lamp_off_tail(doubled, noise);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &brighter, &e) == 0);
  for(uint32_t channel = 0; channel < 3; channel++) {
    CHECK_NEAR(brighter.read_noise_sigma_dn[channel],
               m.read_noise_sigma_dn[channel], 1e-9);
    CHECK_NEAR(brighter.dmax[channel] - m.dmax[channel], log10(2), 1e-9);
  }
}

static void test_column_clipped_on_every_white_line_is_refused(void) {
  ft_dmax_measure m;
  ft_err e;
  make_burst_with_lamp_off_tail(span, noise);
  for(uint32_t line = DARK_LINES; line < DARK_LINES + WHITE_LINES; line++) {
    burst[(line * PIXELS + 7) * 3 + 1] = FT_ADC_RAW_MAX;
  }
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "clipped") != NULL);
}

static void test_channel_ten_times_noisier_is_refused_as_not_clean(void) {
  const int32_t noisy[3] = {10 * MEASURED_CCD_READ_NOISE_DN,
                            MEASURED_CCD_READ_NOISE_DN,
                            MEASURED_CCD_READ_NOISE_DN};
  ft_dmax_measure m;
  ft_err e;
  make_burst_with_lamp_off_tail(span, noisy);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "not clean") != NULL);
}

static void test_too_few_dark_lines_before_the_white_are_refused(void) {
  const uint32_t first_line = DARK_LINES - 30;
  ft_dmax_measure m;
  ft_err e;
  make_burst_with_lamp_off_tail(span, noise);
  const uint16_t* late = burst + (size_t)first_line * PIXELS * 3;
  CHECK(ft_measure_dmax(late, LINES - first_line, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "dark") != NULL);
}

static void test_no_lines_no_pixels_or_no_scale_is_refused(void) {
  ft_dmax_measure m;
  ft_err e;
  CHECK(ft_measure_dmax(burst, 0, PIXELS, 6300, &m, &e) == -1);
  CHECK(ft_measure_dmax(burst, LINES, 0, 6300, &m, &e) == -1);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 0, &m, &e) == -1);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, NAN, &m, &e) == -1);
}

static void test_pixels_past_the_ccd_are_refused_before_reading(void) {
  ft_dmax_measure m;
  ft_err e;
  CHECK(ft_measure_dmax(burst, LINES, FT_CCD_PIXELS_READ + 1, 6300, &m, &e) ==
        -1);
  CHECK(strstr(e.message, "pixels") != NULL);
  CHECK(ft_measure_dmax(burst, LINES, UINT32_MAX, 6300, &m, &e) == -1);
}

static void test_too_few_white_lines_are_refused(void) {
  ft_dmax_measure m;
  ft_err e;
  make_burst_with_lamp_off_tail(span, noise);
  CHECK(ft_measure_dmax(burst, DARK_LINES + 19, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "19 white") != NULL);
}

static void test_channel_without_span_is_refused(void) {
  ft_dmax_measure m;
  ft_err e;
  make_burst_with_lamp_off_tail(span, noise);
  for(uint32_t line = DARK_LINES; line < DARK_LINES + WHITE_LINES; line++) {
    for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
      burst[(line * PIXELS + pixel) * 3 + 1] =
        (uint16_t)get_fixed_pattern_black_dn(pixel, 1);
    }
  }
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "channel 1 has no span or no noise") != NULL);
}

static ft_dmax_table make_full_table(const ft_dmax_measure* m) {
  ft_dmax_table table = {0};
  for(uint32_t index = 0; index < FT_DMAX_TABLE_ROWS_MAX; index++) {
    ft_dmax_measure row = *m;
    row.optical_scale_ppi = 1500 + 100 * index;
    ft_put_dmax_measure(&table, &row);
  }
  return table;
}

static void test_newest_row_of_a_scale_replaces_its_old_one_at_the_end(void) {
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_table table = make_full_table(&m);
  CHECK(table.count == FT_DMAX_TABLE_ROWS_MAX);
  ft_dmax_measure again = m;
  again.optical_scale_ppi = 1500;
  again.mean_white_minus_dark_dn[0] = 1234;
  ft_put_dmax_measure(&table, &again);
  CHECK(table.count == FT_DMAX_TABLE_ROWS_MAX);
  CHECK(table.rows[0].optical_scale_ppi == 1600);
  CHECK(table.rows[FT_DMAX_TABLE_ROWS_MAX - 1].mean_white_minus_dark_dn[0] ==
        1234);
}

static void test_full_table_drops_its_oldest_row_for_a_new_scale(void) {
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_table table = make_full_table(&m);
  ft_dmax_measure again = m;
  again.optical_scale_ppi = 1500;
  ft_put_dmax_measure(&table, &again);
  ft_put_dmax_measure(&table, &m);
  CHECK(table.count == FT_DMAX_TABLE_ROWS_MAX &&
        table.rows[0].optical_scale_ppi == 1700);
}

static ft_dmax_table make_small_table(ft_dmax_measure* m) {
  ft_dmax_table small = {0};
  strcpy(m->taken_text_or_empty, "2026-11-17");
  ft_put_dmax_measure(&small, m);
  ft_dmax_measure untimed = *m;
  untimed.optical_scale_ppi = 2000;
  untimed.taken_text_or_empty[0] = '\0';
  ft_put_dmax_measure(&small, &untimed);
  return small;
}

static void test_table_text_reads_back_to_its_precision(void) {
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_table small = make_small_table(&m);
  ft_err e;
  char text[1024];
  size_t length = ft_format_dmax_table(&small, text, sizeof text);
  CHECK(length == strlen(text) && length < sizeof text);
  ft_dmax_table read_back = {0};
  CHECK(ft_parse_dmax_table(&read_back, text, length, &e) == 0);
  CHECK(read_back.count == 2);
  CHECK(read_back.rows[0].optical_scale_ppi == 6300);
  CHECK(strcmp(read_back.rows[0].taken_text_or_empty, "2026-11-17") == 0);
  CHECK(read_back.rows[1].taken_text_or_empty[0] == '\0');
  CHECK(read_back.rows[0].dark_lines == DARK_LINES);
  for(uint32_t channel = 0; channel < 3; channel++) {
    CHECK_NEAR(read_back.rows[0].mean_white_minus_dark_dn[channel],
               m.mean_white_minus_dark_dn[channel], 0.005);
    CHECK_NEAR(read_back.rows[0].read_noise_sigma_dn[channel],
               m.read_noise_sigma_dn[channel], 0.0005);
    CHECK_NEAR(read_back.rows[0].dmax[channel], m.dmax[channel], 1e-3);
  }
}

static void test_format_into_a_small_buffer_cuts_short_and_returns_whole_length(
  void) {
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_table small = make_small_table(&m);
  char text[1024];
  size_t length = ft_format_dmax_table(&small, text, sizeof text);
  char tiny[16];
  CHECK(ft_format_dmax_table(&small, tiny, sizeof tiny) == length);
  CHECK(strlen(tiny) == sizeof tiny - 1);
}

static void test_empty_text_is_an_empty_table(void) {
  ft_dmax_table read_back = {0};
  ft_err e;
  CHECK(ft_parse_dmax_table(&read_back, "", 0, &e) == 0);
  CHECK(read_back.count == 0);
}

static void test_bad_table_text_is_refused_and_leaves_the_table(void) {
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_table small = make_small_table(&m);
  ft_err e;
  char text[1024];
  size_t length = ft_format_dmax_table(&small, text, sizeof text);
  CHECK(ft_parse_dmax_table(&small, text, length, &e) == 0);
  static const char junk[] = "junk\n";
  static const char missing_value[] =
    "6300 185 53 330 330 330 3000 2000 2000 3 3 3\n";
  static const char span_past_adc_top[] =
    "6300 185 53 330 330 330 16100 2000 2000 3 3 3 -\n";
  static const char no_noise[] =
    "6300 185 53 330 330 330 3000 2000 2000 0 3 3 -\n";
  static const char too_few_lines[] =
    "6300 10 53 330 330 330 3000 2000 2000 3 3 3 -\n";
  static const char extra_word[] =
    "6300 185 53 330 330 330 3000 2000 2000 3 3 3 - x\n";
  static const char* const bad[] = {
    junk, missing_value, span_past_adc_top, no_noise, too_few_lines, extra_word,
  };
  for(size_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    CHECK(ft_parse_dmax_table(&small, bad[index], strlen(bad[index]), &e) ==
          -1);
    CHECK(small.count == 2);
  }
}

static void test_the_white_that_clipped_is_kept_as_a_comment(void) {
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_table table = make_small_table(&m);
  ft_clipping_white white = {"2026-12-31_001.preview2", 10412, 9800};
  table.clipping_white = white;
  char text[2048];
  size_t length = ft_format_dmax_table(&table, text, sizeof text);
  CHECK(
    strstr(text, "\n# clipping white 10412 9800 2026-12-31_001.preview2\n") !=
    NULL);
  ft_dmax_table read_back = {0};
  ft_err e;
  CHECK(ft_parse_dmax_table(&read_back, text, length, &e) == 0);
  CHECK(read_back.count == 2);
  CHECK(strcmp(read_back.clipping_white.learned_on_strip,
               white.learned_on_strip) == 0);
  CHECK(read_back.clipping_white.dn_or_0 == 10412);
  CHECK(read_back.clipping_white.dn_or_0_for_that_strip == 9800);
  static const char spaced[] =
    "# clipping white 10412 9800 2025 Brazil Fuji 200.preview2\r\n";
  CHECK(ft_parse_dmax_table(&read_back, spaced, strlen(spaced), &e) == 0);
  CHECK(strcmp(read_back.clipping_white.learned_on_strip,
               "2025 Brazil Fuji 200.preview2") == 0);
  CHECK(read_back.clipping_white.dn_or_0_for_that_strip == 9800);
  static const char broken[] = "# clipping white 10412 9800\n";
  CHECK(ft_parse_dmax_table(&read_back, broken, strlen(broken), &e) == 0);
  CHECK(read_back.clipping_white.dn_or_0 == 0);
}

static void test_table_rows_take_any_spacing_and_a_date_of_31_bytes(void) {
  ft_dmax_table read_back = {0};
  ft_err e;
  static const char tabs_and_31[] =
    "\t6300\t185 53  330 330 330 3000 2000 2000 3 3 3 "
    "abcdefghijklmnopqrstuvwxyz01234 \r\n";
  CHECK(ft_parse_dmax_table(&read_back, tabs_and_31, strlen(tabs_and_31), &e) ==
        0);
  CHECK(read_back.count == 1 && read_back.rows[0].dark_lines == 185);
  CHECK(strcmp(read_back.rows[0].taken_text_or_empty,
               "abcdefghijklmnopqrstuvwxyz01234") == 0);
  static const char* const bad[] = {
    "6300 185 53 330 330 330 3000 2000 2000 3 3 3 "
    "abcdefghijklmnopqrstuvwxyz012345\n",
    "6300 185.5 53 330 330 330 3000 2000 2000 3 3 3 -\n",
    "6300 185 53 330 330 330 3000 2000 2000 3 3 x -\n",
  };
  for(size_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    CHECK(ft_parse_dmax_table(&read_back, bad[index], strlen(bad[index]), &e) ==
          -1);
    CHECK(strstr(e.message, "expected scale") != NULL);
  }
}

static void test_more_rows_than_the_table_holds_are_refused(void) {
  ft_dmax_measure m = measure_clean_burst();
  ft_dmax_table small = make_small_table(&m);
  ft_err e;
  char many[2048] = "";
  for(uint32_t index = 0; index <= FT_DMAX_TABLE_ROWS_MAX; index++) {
    char row[128];
    snprintf(row, sizeof row, "%u 185 53 330 330 330 3000 2000 2000 3 3 3 -\n",
             (unsigned)(1500 + 100 * index));
    strcat(many, row);
  }
  CHECK(ft_parse_dmax_table(&small, many, strlen(many), &e) == -1);
  CHECK(strstr(e.message, "rows") != NULL && small.count == 2);
}

int main(void) {
  test_dmax_is_log10_of_span_over_sigma_without_the_lamp_off_tail();
  test_twice_the_lamp_raises_dmax_by_log10_2_at_the_same_sigma();
  test_column_clipped_on_every_white_line_is_refused();
  test_channel_ten_times_noisier_is_refused_as_not_clean();
  test_too_few_dark_lines_before_the_white_are_refused();
  test_no_lines_no_pixels_or_no_scale_is_refused();
  test_pixels_past_the_ccd_are_refused_before_reading();
  test_too_few_white_lines_are_refused();
  test_channel_without_span_is_refused();
  test_newest_row_of_a_scale_replaces_its_old_one_at_the_end();
  test_full_table_drops_its_oldest_row_for_a_new_scale();
  test_table_text_reads_back_to_its_precision();
  test_format_into_a_small_buffer_cuts_short_and_returns_whole_length();
  test_empty_text_is_an_empty_table();
  test_bad_table_text_is_refused_and_leaves_the_table();
  test_more_rows_than_the_table_holds_are_refused();
  test_table_rows_take_any_spacing_and_a_date_of_31_bytes();
  test_the_white_that_clipped_is_kept_as_a_comment();
  return TEST_DONE();
}
