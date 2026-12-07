/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_dng_stream.h"
#include "ft_endian.h"
#include "qx_box_average.h"
#include "test/ftest.h"

#define DNG_ROWS 4
#define DNG_COLUMNS 4
#define BOX_ROWS 2
#define BOX_COLUMNS 2
#define FULL_SCALE 65535.0

static void put_sample(uint8_t* rows, int row, int column, int channel,
                       uint16_t value) {
  ft_write_little_endian16(
    rows + ((size_t)row * DNG_COLUMNS + (size_t)column) * 6 + 2 * channel,
    value);
}

static void fill_rows(uint8_t rows[DNG_ROWS * DNG_COLUMNS * 6]) {
  for(int row = 0; row < DNG_ROWS; row++)
    for(int column = 0; column < DNG_COLUMNS; column++)
      for(int channel = 0; channel < 3; channel++)
        put_sample(rows, row, column, channel,
                   (uint16_t)(1000 * (row + 1) + 100 * column + channel));
}

static double mean_of(int first_row, int first_column, int channel) {
  double sum = 0;
  for(int row = first_row; row < first_row + 2; row++)
    for(int column = first_column; column < first_column + 2; column++)
      sum += (1000 * (row + 1) + 100 * column + channel) / FULL_SCALE;
  return sum / 4;
}

static void test_rows_average_into_their_boxes(void) {
  qx_box_average boxes;
  uint8_t rows[DNG_ROWS * DNG_COLUMNS * 6];
  fill_rows(rows);
  CHECK(qx_box_average_begin(&boxes, DNG_ROWS, DNG_COLUMNS, BOX_COLUMNS,
                             BOX_ROWS, NULL) == 0);
  CHECK(qx_box_average_add_dng_rows(&boxes, rows, DNG_ROWS, NULL) == 0);
  CHECK(boxes.dng_rows_in == DNG_ROWS);
  CHECK_NEAR(boxes.image.pixels[0], mean_of(0, 0, 0), 1e-6);
  CHECK_NEAR(boxes.image.pixels[3 + 2], mean_of(0, 2, 2), 1e-6);
  CHECK_NEAR(boxes.image.pixels[(BOX_COLUMNS + 1) * 3 + 1], mean_of(2, 2, 1),
             1e-6);
  qx_box_average_free(&boxes);
  CHECK(boxes.image.pixels == NULL && boxes.box_column_of == NULL);
}

static void test_rows_given_in_turns_average_the_same(void) {
  qx_box_average whole, in_turns;
  uint8_t rows[DNG_ROWS * DNG_COLUMNS * 6];
  size_t row_bytes = DNG_COLUMNS * 6;
  fill_rows(rows);
  qx_box_average_begin(&whole, DNG_ROWS, DNG_COLUMNS, BOX_COLUMNS, BOX_ROWS,
                       NULL);
  qx_box_average_begin(&in_turns, DNG_ROWS, DNG_COLUMNS, BOX_COLUMNS, BOX_ROWS,
                       NULL);
  qx_box_average_add_dng_rows(&whole, rows, DNG_ROWS, NULL);
  for(int row = 0; row < DNG_ROWS; row++)
    qx_box_average_add_dng_rows(&in_turns, rows + row * row_bytes, 1, NULL);
  CHECK(memcmp(whole.image.pixels, in_turns.image.pixels,
               BOX_ROWS * BOX_COLUMNS * 3 * sizeof(float)) == 0);
  qx_box_average_free(&whole);
  qx_box_average_free(&in_turns);
}

static void test_rows_past_the_last_are_ignored(void) {
  qx_box_average boxes;
  uint8_t rows[DNG_ROWS * DNG_COLUMNS * 6];
  fill_rows(rows);
  qx_box_average_begin(&boxes, 2, DNG_COLUMNS, BOX_COLUMNS, 1, NULL);
  CHECK(qx_box_average_add_dng_rows(&boxes, rows, DNG_ROWS, NULL) == 0);
  CHECK(boxes.dng_rows_in == 2);
  qx_box_average_free(&boxes);
}

int main(void) {
  test_rows_average_into_their_boxes();
  test_rows_given_in_turns_average_the_same();
  test_rows_past_the_last_are_ignored();
  return TEST_DONE();
}
