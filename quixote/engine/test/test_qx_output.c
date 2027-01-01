/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_sha256.h"
#include "qx_output.h"
#include "test/ftest.h"

#define PIXELS 8
#define CALIBRATION_DARK_LINES 12
#define CALIBRATION_WHITE_LINES 12
#define CALIBRATION_LINES (CALIBRATION_DARK_LINES + CALIBRATION_WHITE_LINES)
#define DARK_LEVEL 1000
#define WHITE_LEVEL 13000
#define SCAN_LINES 40
#define LINE_VALUES (PIXELS * 3)
#define ROWS_AFTER_THE_REALIGN \
  (SCAN_LINES - 2 * FT_CCD_ROW_SPACING_LINES_AT_BIN_1)

static uint16_t calibration[CALIBRATION_LINES * LINE_VALUES];
static uint16_t scan[SCAN_LINES * LINE_VALUES];
static char meta[128];

static void make_window(void) {
  for(size_t i = 0; i < sizeof calibration / sizeof calibration[0]; i++)
    calibration[i] =
      i / LINE_VALUES < CALIBRATION_DARK_LINES ? DARK_LEVEL : WHITE_LEVEL;
  for(size_t i = 0; i < sizeof scan / sizeof scan[0]; i++)
    scan[i] = (uint16_t)(DARK_LEVEL + (i * 37) % (WHITE_LEVEL - DARK_LEVEL));
  snprintf(meta, sizeof meta, "px=%d\nx=0\nbin=1\nppi=2000\nlines=%d\n", PIXELS,
           SCAN_LINES);
}

static qx_output_window whole_window(void) {
  qx_output_window window = {
    calibration,  sizeof calibration,         NULL, 0, meta,
    strlen(meta), FT_DEFAULT_CCD_CENTRE_PIXEL};
  return window;
}

static int32_t begin_whole_window_dng(qx_output* output, qx_out* reply,
                                      char text[QX_OUTPUT_TEXT_BYTES],
                                      ft_err* error) {
  qx_output_window window = whole_window();
  return qx_output_dng_begin(output, QX_OUTPUT_WHOLE_WINDOW_FRAME, &window, "",
                             0, "", 0, 0, text, reply, error);
}

static void test_a_whole_window_dng_has_every_row_and_its_digest(void) {
  qx_output* output = calloc(1, sizeof *output);
  qx_out reply = {NULL, 0, 0};
  char text[QX_OUTPUT_TEXT_BYTES], expected_text[64], hex[FT_SHA256_HEX_BYTES];
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  ft_sha256_state file;
  ft_err error = {""};
  int32_t handle = begin_whole_window_dng(output, &reply, text, &error);
  CHECK(handle == 1);
  snprintf(expected_text, sizeof expected_text, "box=0 0 %d %d\nppi=2000\n",
           ROWS_AFTER_THE_REALIGN, PIXELS);
  CHECK(strcmp(text, expected_text) == 0);
  CHECK(reply.length > 0);
  ft_sha256_begin(&file);
  ft_sha256_add(&file, reply.bytes, reply.length);
  uint64_t file_bytes = reply.length;
  CHECK(qx_output_dng_lines(output, handle, scan, sizeof scan, &reply,
                            &error) == 0);
  CHECK(reply.length == (size_t)ROWS_AFTER_THE_REALIGN * PIXELS * 6);
  ft_sha256_add(&file, reply.bytes, reply.length);
  file_bytes += reply.length;
  ft_sha256_end(&file, digest);
  ft_sha256_hex(digest, hex);
  CHECK(qx_output_dng_end(output, handle, &reply, &error) == 0);
  char expected_end[256];
  snprintf(expected_end, sizeof expected_end,
           "{\"sha256\":\"%s\",\"bytes\":%llu,\"columns\":%d,\"rows\":%d}", hex,
           (unsigned long long)file_bytes, PIXELS, ROWS_AFTER_THE_REALIGN);
  CHECK(reply.length == strlen(expected_end));
  CHECK(memcmp(reply.bytes, expected_end, reply.length) == 0);
  CHECK(output->dngs[0] == NULL);
  qx_out_free(&reply);
  qx_output_free(output);
  free(output);
}

static void test_a_dng_ended_short_says_how_many_rows_came(void) {
  qx_output* output = calloc(1, sizeof *output);
  qx_out reply = {NULL, 0, 0};
  char text[QX_OUTPUT_TEXT_BYTES], expected[64];
  ft_err error = {""};
  int32_t handle = begin_whole_window_dng(output, &reply, text, &error);
  CHECK(qx_output_dng_end(output, handle, &reply, &error) == -1);
  snprintf(expected, sizeof expected, "dng: 0 of %d rows",
           ROWS_AFTER_THE_REALIGN);
  CHECK(strcmp(error.message, expected) == 0);
  CHECK(output->dngs[0] == NULL);
  qx_out_free(&reply);
  free(output);
}

static void test_the_dng_writer_refuses_what_it_cannot_write(void) {
  qx_output* output = calloc(1, sizeof *output);
  qx_out reply = {NULL, 0, 0};
  char text[QX_OUTPUT_TEXT_BYTES];
  ft_err error = {""};
  int32_t handle = begin_whole_window_dng(output, &reply, text, &error);
  CHECK(begin_whole_window_dng(output, &reply, text, &error) == -1);
  CHECK(strcmp(error.message, "dng: that frame is open already") == 0);
  CHECK(qx_output_dng_lines(output, handle, scan, 5, &reply, &error) == -1);
  CHECK(strcmp(error.message, "dng: not whole lines") == 0);
  CHECK(qx_output_dng_lines(output, 9, scan, sizeof scan, &reply, &error) ==
        -1);
  CHECK(strcmp(error.message, "dng: no such handle") == 0);
  CHECK(qx_output_dng_abort(output, handle, &error) == 0);
  CHECK(qx_output_dng_abort(output, handle, &error) == -1);
  qx_out_free(&reply);
  free(output);
}

static void test_a_bad_dng_date_is_refused(void) {
  char text[FT_DNG_STREAM_DESCRIPTION_MAX];
  char stamp[QX_OUTPUT_DNG_DATE_TIME_BYTES];
  ft_err error = {""};
  CHECK(qx_output_copy_dng_description_and_date(
          "roll 7", 6, "2026:12:07 10:11:12", 19, text, stamp, &error) == 0);
  CHECK(strcmp(text, "roll 7") == 0);
  CHECK(strcmp(stamp, "2026:12:07 10:11:12") == 0);
  CHECK(qx_output_copy_dng_description_and_date("", 0, "2026-12-07", 10, text,
                                                stamp, &error) == -1);
  CHECK(strcmp(error.message, "dng: the date is YYYY:MM:DD HH:MM:SS") == 0);
}

static void test_the_file_digest_is_the_sha256_of_its_bytes(void) {
  qx_output* output = calloc(1, sizeof *output);
  qx_out reply = {NULL, 0, 0};
  ft_err error = {""};
  static const char expected[] =
    "{\"sha256\":"
    "\"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\","
    "\"bytes\":3}";
  CHECK(qx_output_digest_add(output, (const uint8_t*)"a", 1, &error) == -1);
  CHECK(strcmp(error.message, "sha256: none begun") == 0);
  qx_output_digest_begin(output);
  CHECK(qx_output_digest_add(output, (const uint8_t*)"ab", 2, &error) == 0);
  CHECK(qx_output_digest_add(output, (const uint8_t*)"c", 1, &error) == 0);
  CHECK(qx_output_digest_end(output, &reply, &error) == 0);
  CHECK(reply.length == strlen(expected));
  CHECK(memcmp(reply.bytes, expected, reply.length) == 0);
  CHECK(qx_output_digest_end(output, &reply, &error) == -1);
  qx_out_free(&reply);
  free(output);
}

static void test_a_turn_changes_the_exif_orientation_and_four_undo_it(void) {
  CHECK(qx_output_exif_orientation_after_turn(1, 0) == 1);
  CHECK(qx_output_exif_orientation_after_turn(1, 90) == 6);
  CHECK(qx_output_exif_orientation_after_turn(1, 180) == 3);
  CHECK(qx_output_exif_orientation_after_turn(1, 270) == 8);
  CHECK(qx_output_exif_orientation_after_turn(5, 360) == 5);
}

int main(void) {
  make_window();
  test_a_whole_window_dng_has_every_row_and_its_digest();
  test_a_dng_ended_short_says_how_many_rows_came();
  test_the_dng_writer_refuses_what_it_cannot_write();
  test_a_bad_dng_date_is_refused();
  test_the_file_digest_is_the_sha256_of_its_bytes();
  test_a_turn_changes_the_exif_orientation_and_four_undo_it();
  return TEST_DONE();
}
