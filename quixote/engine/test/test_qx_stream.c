/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_preview.h"
#include "qx_stream.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define PIXELS FT_PREVIEW_PIXEL_COUNT
#define LINE_VALUES (PIXELS * 3)
#define CALIBRATION_DARK_LINES 12
#define CALIBRATION_WHITE_LINES 12
#define CALIBRATION_LINES (CALIBRATION_DARK_LINES + CALIBRATION_WHITE_LINES)
#define DARK_LEVEL 1000
#define WHITE_LEVEL 13000
#define FED_LINES 10
#define LINES_THE_REALIGN_HOLDS_BACK 2

static uint16_t calibration[CALIBRATION_LINES * LINE_VALUES];
static uint16_t lines[FED_LINES * LINE_VALUES];
static char meta[96];

static int32_t count_frames_taken(void* taker, const ft_stream_frame* detected,
                                  const float base_transmittance[3],
                                  bool has_film_base, ft_err* error) {
  (void)detected;
  (void)base_transmittance;
  (void)has_film_base;
  (void)error;
  (*(int*)taker)++;
  return 0;
}

static void make_preview(int32_t bin) {
  for(size_t i = 0; i < sizeof calibration / sizeof calibration[0]; i++)
    calibration[i] =
      i / LINE_VALUES < CALIBRATION_DARK_LINES ? DARK_LEVEL : WHITE_LEVEL;
  for(size_t i = 0; i < sizeof lines / sizeof lines[0]; i++)
    lines[i] = (DARK_LEVEL + WHITE_LEVEL) / 2;
  snprintf(meta, sizeof meta, "px=%d\nx=%d\nbin=%d\n", PIXELS,
           FT_PREVIEW_FIRST_PIXEL, (int)bin);
}

static int32_t begin_on(qx_stream* stream, const char* holder_id,
                        ft_err* error) {
  return qx_stream_begin(stream, calibration, sizeof calibration, NULL, 0, meta,
                         strlen(meta), FT_FILM_NEGATIVE,
                         ft_find_holder(holder_id), error);
}

static int32_t begin(qx_stream* stream, ft_err* error) {
  return begin_on(stream, "24x217", error);
}

static void test_only_a_standard_preview_streams(void) {
  qx_stream* stream = calloc(1, sizeof *stream);
  ft_err error = {""};
  make_preview(1);
  CHECK(begin(stream, &error) == -1);
  CHECK(strcmp(error.message,
               "stream: not a standard preview (px, x, bin=12)") == 0);
  CHECK(stream->state == QX_STREAM_NONE);
  qx_stream_free(stream);
  free(stream);
}

static void test_lines_go_in_only_while_open(void) {
  qx_stream* stream = calloc(1, sizeof *stream);
  ft_err error = {""};
  int frames_taken = 0;
  make_preview(12);
  CHECK(qx_stream_feed(stream, lines, sizeof lines, count_frames_taken,
                       &frames_taken, &error) == -1);
  CHECK(strcmp(error.message, "stream: not begun") == 0);
  CHECK(begin(stream, &error) == 0);
  CHECK(stream->state == QX_STREAM_OPEN);
  CHECK(qx_stream_feed(stream, lines, sizeof lines - 2, count_frames_taken,
                       &frames_taken, &error) == -1);
  CHECK(strcmp(error.message, "stream: not whole lines") == 0);
  CHECK(qx_stream_feed(stream, lines, sizeof lines, count_frames_taken,
                       &frames_taken, &error) == 0);
  CHECK(stream->row_count == FED_LINES - LINES_THE_REALIGN_HOLDS_BACK);
  CHECK(qx_stream_strip_view(stream).row_count == stream->row_count);
  CHECK(qx_stream_strip_view(stream).pixels_per_line == PIXELS);
  CHECK(qx_stream_end(stream, count_frames_taken, &frames_taken, &error) == 0);
  CHECK(stream->state == QX_STREAM_ENDED);
  CHECK(qx_stream_feed(stream, lines, sizeof lines, count_frames_taken,
                       &frames_taken, &error) == -1);
  CHECK(strcmp(error.message, "stream: already ended") == 0);
  CHECK(frames_taken == 0);
  qx_stream_free(stream);
  CHECK(stream->rows == NULL);
  CHECK(stream->state == QX_STREAM_NONE);
  free(stream);
}

static void test_a_holder_without_frame_bands_streams_without_frames(void) {
  qx_stream* stream = calloc(1, sizeof *stream);
  ft_err error = {""};
  int frames_taken = 0;
  make_preview(12);
  snprintf(meta, sizeof meta, "px=%d\nppi=266.6667\nx=%d\nbin=12\n", PIXELS,
           FT_PREVIEW_FIRST_PIXEL);
  CHECK(begin(stream, &error) == 0);
  qx_stream_free(stream);
  CHECK(begin_on(stream, "3x6x6", &error) == 0);
  CHECK_NEAR(stream->axes.mm_per_line, 25.4 / 266.6667, 1e-12);
  CHECK(qx_stream_feed(stream, lines, sizeof lines, count_frames_taken,
                       &frames_taken, &error) == 0);
  CHECK(stream->row_count == FED_LINES - LINES_THE_REALIGN_HOLDS_BACK);
  CHECK(qx_stream_end(stream, count_frames_taken, &frames_taken, &error) == 0);
  CHECK(frames_taken == 0);
  qx_stream_free(stream);
  CHECK(begin_on(stream, "no-such-holder", &error) == 0);
  CHECK(qx_stream_end(stream, count_frames_taken, &frames_taken, &error) == 0);
  CHECK(frames_taken == 0);
  qx_stream_free(stream);
  free(stream);
}

int main(void) {
  load_repo_holders();
  test_only_a_standard_preview_streams();
  test_lines_go_in_only_while_open();
  test_a_holder_without_frame_bands_streams_without_frames();
  return TEST_DONE();
}
