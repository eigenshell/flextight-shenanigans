/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_jpeg.h"
#include "ft_output.h"
#include "ft_print.h"
#include "qx_develop.h"
#include "test/ftest.h"

#define WIDTH 21
#define HEIGHT 141
QX_DEVELOP_STATIC_ASSERT(
  HEIGHT > QX_DEVELOP_BAND_ROWS &&
    HEIGHT < 2 * QX_DEVELOP_BAND_ROWS &&
    (HEIGHT - QX_DEVELOP_BAND_ROWS) % FT_JPEG_BLOCK_SIDE,
  height_is_a_full_band_then_a_short_one_not_whole_blocks);
#define THUMB_WIDTH 5
#define BLOCKS_ACROSS ((WIDTH + FT_JPEG_BLOCK_SIDE - 1) / FT_JPEG_BLOCK_SIDE)
#define BAND_COEFFICIENTS    \
  (BLOCKS_ACROSS *           \
   FT_JPEG_BAND_BLOCK_ROWS * \
   FT_JPEG_COMPONENTS *      \
   FT_JPEG_BLOCK_COEFFICIENTS)

typedef struct jpeg_file {
  uint8_t bytes[1 << 16];
  size_t length;
} jpeg_file;

static int32_t append_to_file(void* context, const uint8_t* bytes,
                              size_t length) {
  jpeg_file* file = context;
  if(file->length + length > sizeof file->bytes) return -1;
  memcpy(file->bytes + file->length, bytes, length);
  file->length += length;
  return 0;
}

static float transmittance[HEIGHT][WIDTH * 3];
static ft_print_render* print;
static ft_output* output;
static uint32_t thumb_column_of_column[WIDTH];

static void make_a_frame(void) {
  ft_recipe recipe;
  ft_err error;
  unsigned seed = 7;
  for(int row = 0; row < HEIGHT; row++)
    for(int value = 0; value < WIDTH * 3; value++) {
      seed = seed * 1103515245u + 12345u;
      transmittance[row][value] = 0.05f + 0.85f * (float)(seed >> 8) / 16777216;
    }
  ft_init_recipe(&recipe, FT_RENDER_NEGATIVE);
  print = ft_new_print_render();
  output = ft_new_output();
  CHECK(print && output);
  CHECK(ft_compile_print(ft_find_emulsion("generic-neg"), &recipe,
                         (ft_tone){0, 0, 0, 0}, print, &error) == 0);
  CHECK(ft_compile_output(FT_SPACE_SRGB, FT_GAMUT_SOFT, output, &error) == 0);
  for(int column = 0; column < WIDTH; column++)
    thumb_column_of_column[column] = (uint32_t)(column * THUMB_WIDTH / WIDTH);
}

static ft_jpeg_stream* begin(jpeg_file* file) {
  ft_jpeg_settings settings;
  ft_jpeg_stream* stream;
  ft_err error;
  ft_init_jpeg_settings(&settings);
  file->length = 0;
  CHECK(ft_begin_jpeg_stream(WIDTH, HEIGHT, &settings, append_to_file, file,
                             &stream, &error) == 0);
  return stream;
}

static void develop_row_by_row(jpeg_file* file) {
  ft_jpeg_stream* stream = begin(file);
  float row[WIDTH * 3];
  uint8_t row_bytes[WIDTH * 3];
  ft_err error;
  for(int y = 0; y < HEIGHT; y++) {
    ft_apply_print(print, transmittance[y], row, WIDTH);
    ft_apply_output(output, row, row, WIDTH);
    ft_quantise_output8(row, row_bytes, WIDTH, (size_t)y * WIDTH);
    CHECK(ft_push_jpeg_rows(stream, row_bytes, 1, &error) == 0);
  }
  CHECK(ft_end_jpeg_stream(stream, &error) == 0);
  ft_free_jpeg_stream(stream);
}

static qx_develop_frame frame_of(ft_jpeg_stream* stream,
                                 const uint32_t* thumb_column_map) {
  qx_develop_frame frame = {
    print,
    output,
    ft_get_jpeg_block_tables_matching_the_headers(stream),
    WIDTH,
    HEIGHT,
    THUMB_WIDTH,
    thumb_column_map};
  return frame;
}

static qx_develop* open_develop(ft_jpeg_stream* stream) {
  qx_develop_frame frame = frame_of(stream, thumb_column_of_column);
  ft_err error;
  qx_develop* develop = qx_develop_open(&frame, &error);
  CHECK(develop != NULL);
  return develop;
}

static void test_bands_are_the_bytes_of_row_by_row(void) {
  static jpeg_file by_rows, by_bands;
  static int16_t coefficients[BAND_COEFFICIENTS];
  static double sums[QX_DEVELOP_BAND_ROWS * THUMB_WIDTH * 3];
  ft_jpeg_stream* stream = begin(&by_bands);
  qx_develop* develop = open_develop(stream);
  ft_err error;
  develop_row_by_row(&by_rows);
  for(uint32_t first = 0; first < HEIGHT; first += QX_DEVELOP_BAND_ROWS) {
    uint32_t rows = HEIGHT - first < QX_DEVELOP_BAND_ROWS
                      ? HEIGHT - first
                      : QX_DEVELOP_BAND_ROWS;
    CHECK(qx_develop_band(develop, transmittance[first], rows, first,
                          coefficients, sums, &error) == 0);
    CHECK(ft_push_jpeg_coefficients(
            stream, coefficients,
            (rows + FT_JPEG_BLOCK_SIDE - 1) / FT_JPEG_BLOCK_SIDE, &error) == 0);
  }
  CHECK(ft_end_jpeg_stream(stream, &error) == 0);
  CHECK(by_bands.length == by_rows.length);
  CHECK(memcmp(by_bands.bytes, by_rows.bytes, by_rows.length) == 0);
  qx_develop_close(develop);
  ft_free_jpeg_stream(stream);
}

static void test_each_row_sums_its_printed_values_by_thumb_column(void) {
  static jpeg_file file;
  static int16_t coefficients[BAND_COEFFICIENTS];
  static double sums[QX_DEVELOP_BAND_ROWS * THUMB_WIDTH * 3];
  const uint32_t first = QX_DEVELOP_BAND_ROWS, rows = HEIGHT - first;
  ft_jpeg_stream* stream = begin(&file);
  qx_develop* develop = open_develop(stream);
  ft_err error;
  CHECK(qx_develop_band(develop, transmittance[first], rows, first,
                        coefficients, sums, &error) == 0);
  for(uint32_t y = 0; y < rows; y++) {
    float printed[WIDTH * 3];
    double want[THUMB_WIDTH * 3] = {0};
    ft_apply_print(print, transmittance[first + y], printed, WIDTH);
    for(int column = 0; column < WIDTH; column++)
      for(int channel = 0; channel < 3; channel++)
        want[thumb_column_of_column[column] * 3 + channel] +=
          printed[column * 3 + channel];
    CHECK(memcmp(want, sums + y * THUMB_WIDTH * 3, sizeof want) == 0);
  }
  qx_develop_close(develop);
  ft_free_jpeg_stream(stream);
}

static void test_a_band_starts_on_128_and_stays_in_the_frame(void) {
  static jpeg_file file;
  static int16_t coefficients[BAND_COEFFICIENTS];
  static double sums[QX_DEVELOP_BAND_ROWS * THUMB_WIDTH * 3];
  ft_jpeg_stream* stream = begin(&file);
  qx_develop* develop = open_develop(stream);
  ft_err error;
  CHECK(qx_develop_band(develop, transmittance[0], 0, 0, coefficients, sums,
                        &error) == -1);
  CHECK(qx_develop_band(develop, transmittance[0], 8, 64, coefficients, sums,
                        &error) == -1);
  CHECK(qx_develop_band(develop, transmittance[0], 129, 0, coefficients, sums,
                        &error) == -1);
  CHECK(qx_develop_band(develop, transmittance[0], 14, 128, coefficients, sums,
                        &error) == -1);
  CHECK(strcmp(error.message,
               "develop: rows 128+14 are not a band of the 141") == 0);
  qx_develop_close(develop);
  ft_free_jpeg_stream(stream);
  qx_develop_close(NULL);
}

static void
test_a_thumb_column_map_outside_the_thumbnail_or_backwards_is_refused(void) {
  static jpeg_file file;
  ft_jpeg_stream* stream = begin(&file);
  uint32_t map[WIDTH];
  qx_develop_frame frame;
  ft_err error;
  memcpy(map, thumb_column_of_column, sizeof map);
  map[WIDTH - 1] = THUMB_WIDTH;
  frame = frame_of(stream, map);
  CHECK(qx_develop_open(&frame, &error) == NULL);
  CHECK(strcmp(error.message, QX_DEVELOP_THUMB_COLUMN_MAP_REFUSAL) == 0);
  memcpy(map, thumb_column_of_column, sizeof map);
  map[0] = 1;
  frame = frame_of(stream, map);
  CHECK(qx_develop_open(&frame, &error) == NULL);
  CHECK(strcmp(error.message, QX_DEVELOP_THUMB_COLUMN_MAP_REFUSAL) == 0);
  frame = frame_of(stream, NULL);
  CHECK(qx_develop_open(&frame, &error) == NULL);
  CHECK(strcmp(error.message, QX_DEVELOP_THUMB_COLUMN_MAP_REFUSAL) == 0);
  frame.thumb_width_or_0_without_thumbnail = 0;
  qx_develop* without_thumbnail = qx_develop_open(&frame, &error);
  CHECK(without_thumbnail != NULL);
  qx_develop_close(without_thumbnail);
  ft_free_jpeg_stream(stream);
}

int main(void) {
  make_a_frame();
  test_bands_are_the_bytes_of_row_by_row();
  test_each_row_sums_its_printed_values_by_thumb_column();
  test_a_band_starts_on_128_and_stays_in_the_frame();
  test_a_thumb_column_map_outside_the_thumbnail_or_backwards_is_refused();
  ft_free_print_render(print);
  ft_free_output(output);
  return TEST_DONE();
}
