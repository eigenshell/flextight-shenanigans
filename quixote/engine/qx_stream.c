/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_stream.h"

#include <stdlib.h>
#include <string.h>

#include "ft_preview.h"
#include "qx_frames.h"

#define RGB_SAMPLES_PER_PIXEL 3
#define RAW_BYTES_PER_SAMPLE 2
#define RAW_BYTES_PER_PIXEL (RGB_SAMPLES_PER_PIXEL * RAW_BYTES_PER_SAMPLE)
#define FLAT_LINES_KEPT_FOR_THE_REALIGN 2
#define MOST_PIXELS_PER_PREVIEW_LINE 20000
#define FIRST_ROW_CAPACITY 1024

void qx_stream_free(qx_stream* stream) {
  qx_flat_free(&stream->flat);
  free(stream->last_two_flat_lines);
  free(stream->rows);
  ft_free_stream_detector(&stream->detector);
  stream->last_two_flat_lines = NULL;
  stream->rows = NULL;
  stream->state = QX_STREAM_NONE;
  stream->detector_frames_taken = 0;
  stream->row_count = 0;
  stream->row_capacity = 0;
  stream->raw_lines_in = 0;
}

int32_t qx_stream_begin(qx_stream* stream, int32_t ccd_centre_pixel,
                        const uint16_t* calibration, size_t calibration_bytes,
                        const char* faulty_text, size_t faulty_text_length,
                        const char* meta, size_t meta_length, ft_film film,
                        const ft_holder* holder, ft_err* error_or_null) {
  const ft_preview* standard = ft_find_preview("standard");
  qx_flat* flat = &stream->flat;
  int64_t pixels;
  size_t calibration_lines;
  qx_stream_free(stream);
  qx_flat_read_meta(flat, meta, meta_length);
  pixels = flat->pixels_per_line;
  if(pixels < 1 ||
     pixels > MOST_PIXELS_PER_PREVIEW_LINE ||
     flat->first_pixel < 0 ||
     flat->bin != standard->bin)
    return ft_fail(error_or_null,
                   "stream: not a standard preview (px, x, bin=12)");
  if(calibration == NULL)
    return ft_fail(error_or_null, "stream: no calibration yet");
  stream->last_two_flat_lines = malloc((size_t)pixels *
                                       RGB_SAMPLES_PER_PIXEL *
                                       FLAT_LINES_KEPT_FOR_THE_REALIGN *
                                       sizeof *stream->last_two_flat_lines);
  if(stream->last_two_flat_lines == NULL) {
    qx_stream_free(stream);
    return ft_fail(error_or_null, "out of memory");
  }
  calibration_lines =
    calibration_bytes / ((size_t)pixels * RAW_BYTES_PER_PIXEL);
  if(qx_flat_begin(flat, calibration, calibration_lines, faulty_text,
                   faulty_text_length, error_or_null)) {
    qx_stream_free(stream);
    return -1;
  }
  stream->has_noise_profile = qx_flat_has_noise_profile(
    calibration, calibration_lines, pixels, stream->noise_profile);
  qx_frames_preview_axes_else_on(meta, meta_length, ccd_centre_pixel, holder,
                                 &stream->axes);
  ft_frame_rules rules = {0};
  memset(&stream->detector, 0, sizeof stream->detector);
  stream->is_detecting_frames =
    holder != NULL && ft_find_frame_rules(holder->id, &rules);
  if(stream->is_detecting_frames &&
     ft_init_stream_detector(&stream->detector, &stream->axes, (int)pixels,
                             film, holder, &rules, error_or_null)) {
    qx_stream_free(stream);
    return -1;
  }
  stream->pixels_per_line = (int32_t)pixels;
  stream->state = QX_STREAM_OPEN;
  stream->has_grid_frame = false;
  return 0;
}

static int32_t refuse_unless_open(const qx_stream* stream,
                                  ft_err* error_or_null) {
  switch(stream->state) {
    case QX_STREAM_NONE:
      return ft_fail(error_or_null, "stream: not begun");
    case QX_STREAM_ENDED:
      return ft_fail(error_or_null, "stream: already ended");
    case QX_STREAM_OPEN:
      break;
  }
  return 0;
}

static int32_t hand_over_new_frames(qx_stream* stream,
                                    qx_stream_take_frame* take_frame,
                                    void* taker, ft_err* error_or_null) {
  while(stream->detector_frames_taken < (int32_t)stream->detector.frame_count) {
    const ft_stream_frame* detected =
      &stream->detector.frames[stream->detector_frames_taken];
    float base_transmittance[3] = {0, 0, 0};
    bool has_film_base =
      ft_get_stream_base(&stream->detector, base_transmittance);
    if(take_frame(taker, detected, base_transmittance, has_film_base,
                  error_or_null))
      return -1;
    stream->has_grid_frame = stream->has_grid_frame || detected->is_from_grid;
    stream->detector_frames_taken++;
  }
  return 0;
}

static int32_t make_room_for_rows(qx_stream* stream, int64_t more_rows,
                                  size_t samples_per_row,
                                  ft_err* error_or_null) {
  int64_t capacity;
  float* grown;
  if(stream->row_count + more_rows <= stream->row_capacity) return 0;
  capacity = stream->row_capacity ? stream->row_capacity : FIRST_ROW_CAPACITY;
  while(capacity < stream->row_count + more_rows) capacity *= 2;
  grown =
    realloc(stream->rows, (size_t)capacity * samples_per_row * sizeof *grown);
  if(grown == NULL) return ft_fail(error_or_null, "out of memory");
  stream->rows = grown;
  stream->row_capacity = capacity;
  return 0;
}

static void realign_into_row(const qx_stream* stream, const float* red_line,
                             size_t samples_per_row, float* row) {
  const float* green_line =
    stream->last_two_flat_lines +
    ((stream->raw_lines_in - 1) % FLAT_LINES_KEPT_FOR_THE_REALIGN) *
      samples_per_row;
  const float* blue_line =
    stream->last_two_flat_lines +
    ((stream->raw_lines_in - 2) % FLAT_LINES_KEPT_FOR_THE_REALIGN) *
      samples_per_row;
  for(size_t c = 0; c < samples_per_row; c += RGB_SAMPLES_PER_PIXEL) {
    row[c] = red_line[c];
    row[c + 1] = green_line[c + 1];
    row[c + 2] = blue_line[c + 2];
  }
}

int32_t qx_stream_feed(qx_stream* stream, const uint16_t* raw, size_t raw_bytes,
                       qx_stream_take_frame* take_frame, void* taker,
                       ft_err* error_or_null) {
  size_t samples_per_row =
    (size_t)stream->pixels_per_line * RGB_SAMPLES_PER_PIXEL;
  size_t lines;
  float* flat_lines;
  if(refuse_unless_open(stream, error_or_null)) return -1;
  if(raw_bytes % (samples_per_row * RAW_BYTES_PER_SAMPLE))
    return ft_fail(error_or_null, "stream: not whole lines");
  lines = raw_bytes / (samples_per_row * RAW_BYTES_PER_SAMPLE);
  if(make_room_for_rows(stream, (int64_t)lines, samples_per_row, error_or_null))
    return -1;
  flat_lines =
    malloc((lines ? lines : 1) * samples_per_row * sizeof *flat_lines);
  if(flat_lines == NULL) return ft_fail(error_or_null, "out of memory");
  if(qx_flat_flatten_lines(&stream->flat, raw, lines, flat_lines)) {
    free(flat_lines);
    return ft_fail(error_or_null, "out of memory");
  }
  for(size_t i = 0; i < lines; i++) {
    const float* line = flat_lines + i * samples_per_row;
    if(stream->raw_lines_in >= FLAT_LINES_KEPT_FOR_THE_REALIGN) {
      float* row = stream->rows + (size_t)stream->row_count * samples_per_row;
      realign_into_row(stream, line, samples_per_row, row);
      stream->row_count++;
      if(stream->is_detecting_frames)
        ft_detect_stream_line(&stream->detector, row);
      if(hand_over_new_frames(stream, take_frame, taker, error_or_null)) {
        free(flat_lines);
        return -1;
      }
    }
    memcpy(stream->last_two_flat_lines +
             (stream->raw_lines_in % FLAT_LINES_KEPT_FOR_THE_REALIGN) *
               samples_per_row,
           line, samples_per_row * sizeof *line);
    stream->raw_lines_in++;
  }
  free(flat_lines);
  return 0;
}

int32_t qx_stream_end(qx_stream* stream, qx_stream_take_frame* take_frame,
                      void* taker, ft_err* error_or_null) {
  if(refuse_unless_open(stream, error_or_null)) return -1;
  if(stream->is_detecting_frames) ft_end_stream_detection(&stream->detector);
  if(hand_over_new_frames(stream, take_frame, taker, error_or_null)) return -1;
  stream->state = QX_STREAM_ENDED;
  return 0;
}

qx_strip_view qx_stream_strip_view(const qx_stream* stream) {
  qx_strip_view strip = {stream->rows, stream->row_count,
                         stream->pixels_per_line, &stream->axes};
  return strip;
}
