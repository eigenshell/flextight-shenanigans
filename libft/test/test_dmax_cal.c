/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_dmax_cal.h"
#include "ft_dmax_text.h"
#include "test/ftest.h"

#define LINES 250
#define PIXELS 50
#define DARK_LINES 200
#define WHITE_LINES 40
#define NOISE_DN 3

static uint16_t burst[LINES * PIXELS * 3];

/* each pixel's own black level (fixed pattern, not noise) */
static int32_t get_black(uint32_t pixel, uint32_t channel) {
  return 300 + (int32_t)(pixel % 7) * 5 + (int32_t)channel * 10;
}

/* A burst as the scanner reads one: 200 dark lines, 40 white, then 10
 * as the lamp goes out (dark on average, but lit on a few pixels). The
 * dark noise is +-noise[c] in a checkerboard, so it averages to 0 over
 * every line and every pixel: sigma^2 = noise^2 x n / (n - 1), exactly.
 * Each dark line drifts by a few DN as a whole, which is not noise. */
static void make_burst(const double span[3], const int32_t noise[3]) {
  for(uint32_t line = 0; line < LINES; line++) {
    for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
      for(uint32_t channel = 0; channel < 3; channel++) {
        int32_t value = get_black(pixel, channel);
        if(line < DARK_LINES) {
          int32_t sign = (line + pixel) % 2 == 0 ? 1 : -1;
          value += sign * noise[channel] + (int32_t)(line % 5) - 2;
        } else if(line < DARK_LINES + WHITE_LINES) {
          value += (int32_t)span[channel];
        } else if(pixel < 4) {
          value += 400;
        }
        burst[(line * PIXELS + pixel) * 3 + channel] = (uint16_t)value;
      }
    }
  }
}

int main(void) {
  const double span[3] = {3000, 1800, 2000};
  const int32_t noise[3] = {NOISE_DN, NOISE_DN, NOISE_DN};
  double sigma = NOISE_DN * sqrt(DARK_LINES / (DARK_LINES - 1.0));
  ft_dmax_measure m;
  ft_err e;

  /* the arithmetic answer: the lamp-off tail is left out */
  make_burst(span, noise);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == 0);
  CHECK(m.scale_ppi == 6300);
  CHECK(m.dark_lines == DARK_LINES && m.white_lines == WHITE_LINES);
  CHECK(m.taken[0] == '\0');
  for(uint32_t channel = 0; channel < 3; channel++) {
    double black = 0;
    for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
      black += get_black(pixel, channel);
    }
    CHECK_NEAR(m.dark[channel], black / PIXELS, 1e-9);
    CHECK_NEAR(m.span[channel], span[channel], 1e-9);
    CHECK_NEAR(m.sigma[channel], sigma, 1e-9);
    CHECK_NEAR(m.dmax[channel], log10(span[channel] / sigma), 1e-12);
  }

  /* a lamp twice as bright: Dmax up by log10(2), sigma as it was */
  const double doubled[3] = {6000, 3600, 4000};
  ft_dmax_measure brighter;
  make_burst(doubled, noise);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &brighter, &e) == 0);
  for(uint32_t channel = 0; channel < 3; channel++) {
    CHECK_NEAR(brighter.sigma[channel], m.sigma[channel], 1e-9);
    CHECK_NEAR(brighter.dmax[channel] - m.dmax[channel], log10(2), 1e-9);
  }

  /* refused: one column clipped on every white line */
  make_burst(span, noise);
  for(uint32_t line = DARK_LINES; line < DARK_LINES + WHITE_LINES; line++) {
    burst[(line * PIXELS + 7) * 3 + 1] = FT_RAW_MAX;
  }
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "clipped") != NULL);
  /* refused: one channel ten times noisier (the dark lines not clean) */
  const int32_t noisy[3] = {10 * NOISE_DN, NOISE_DN, NOISE_DN};
  make_burst(span, noisy);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "not clean") != NULL);
  /* refused: too few dark lines before the white (30 lines: the burst
   * starts at line 170) */
  make_burst(span, noise);
  const uint16_t* late = burst + (size_t)170 * PIXELS * 3;
  CHECK(ft_measure_dmax(late, LINES - 170, PIXELS, 6300, &m, &e) == -1);
  CHECK(strstr(e.message, "dark") != NULL);
  /* refused: no lines, no pixels, no scale */
  CHECK(ft_measure_dmax(burst, 0, PIXELS, 6300, &m, &e) == -1);
  CHECK(ft_measure_dmax(burst, LINES, 0, 6300, &m, &e) == -1);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 0, &m, &e) == -1);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, NAN, &m, &e) == -1);

  /* the table: a scale's newest row replaces its old one and moves to
   * the end; a full table drops its oldest */
  make_burst(span, noise);
  CHECK(ft_measure_dmax(burst, LINES, PIXELS, 6300, &m, &e) == 0);
  ft_dmax_table table = {0};
  for(uint32_t index = 0; index < FT_DMAX_TABLE_MAX; index++) {
    ft_dmax_measure row = m;
    row.scale_ppi = 1500 + 100 * index;
    ft_put_dmax_measure(&table, &row);
  }
  CHECK(table.count == FT_DMAX_TABLE_MAX);
  ft_dmax_measure again = m;
  again.scale_ppi = 1500;
  again.span[0] = 1234;
  ft_put_dmax_measure(&table, &again);
  CHECK(table.count == FT_DMAX_TABLE_MAX);
  CHECK(table.rows[0].scale_ppi == 1600);
  CHECK(table.rows[FT_DMAX_TABLE_MAX - 1].span[0] == 1234);
  ft_put_dmax_measure(&table, &m); /* 6300: new, the oldest (1600) goes */
  CHECK(table.count == FT_DMAX_TABLE_MAX && table.rows[0].scale_ppi == 1700);

  /* the file: written and read back, to its precision */
  ft_dmax_table small = {0};
  strcpy(m.taken, "2026-11-17");
  ft_put_dmax_measure(&small, &m);
  ft_dmax_measure untimed = m;
  untimed.scale_ppi = 2000;
  untimed.taken[0] = '\0';
  ft_put_dmax_measure(&small, &untimed);
  char text[1024];
  size_t length = ft_format_dmax_table(&small, text, sizeof text);
  CHECK(length == strlen(text) && length < sizeof text);
  ft_dmax_table read_back = {0};
  CHECK(ft_parse_dmax_table(&read_back, text, length, &e) == 0);
  CHECK(read_back.count == 2);
  CHECK(read_back.rows[0].scale_ppi == 6300);
  CHECK(strcmp(read_back.rows[0].taken, "2026-11-17") == 0);
  CHECK(read_back.rows[1].taken[0] == '\0');
  CHECK(read_back.rows[0].dark_lines == DARK_LINES);
  for(uint32_t channel = 0; channel < 3; channel++) {
    CHECK_NEAR(read_back.rows[0].span[channel], m.span[channel], 0.005);
    CHECK_NEAR(read_back.rows[0].sigma[channel], m.sigma[channel], 0.0005);
    CHECK_NEAR(read_back.rows[0].dmax[channel], m.dmax[channel], 1e-3);
  }
  /* too small a buffer: cut short, the length still whole */
  char tiny[16];
  CHECK(ft_format_dmax_table(&small, tiny, sizeof tiny) == length);
  CHECK(strlen(tiny) == sizeof tiny - 1);

  /* empty text: an empty table */
  CHECK(ft_parse_dmax_table(&read_back, "", 0, &e) == 0);
  CHECK(read_back.count == 0);
  /* refused, the table untouched: junk, a missing value, a span past the
   * ADC's top, no noise, too few lines, too many rows */
  CHECK(ft_parse_dmax_table(&small, text, length, &e) == 0);
  static const char* const bad[] = {
    "junk\n",
    "6300 185 53 330 330 330 3000 2000 2000 3 3 3\n",
    "6300 185 53 330 330 330 16100 2000 2000 3 3 3 -\n",
    "6300 185 53 330 330 330 3000 2000 2000 0 3 3 -\n",
    "6300 10 53 330 330 330 3000 2000 2000 3 3 3 -\n",
    "6300 185 53 330 330 330 3000 2000 2000 3 3 3 - x\n",
  };
  for(size_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    CHECK(ft_parse_dmax_table(&small, bad[index], strlen(bad[index]), &e) ==
          -1);
    CHECK(small.count == 2);
  }
  char many[2048] = "";
  for(uint32_t index = 0; index <= FT_DMAX_TABLE_MAX; index++) {
    char row[128];
    snprintf(row, sizeof row,
             "%u 185 53 330 330 330 3000 2000 2000 3 3 3 -\n",
             (unsigned)(1500 + 100 * index));
    strcat(many, row);
  }
  CHECK(ft_parse_dmax_table(&small, many, strlen(many), &e) == -1);
  CHECK(strstr(e.message, "rows") != NULL && small.count == 2);

  return TEST_DONE();
}
