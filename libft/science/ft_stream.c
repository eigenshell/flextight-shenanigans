/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_stream.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_geom.h"

#define MAX_BIN 12

struct ft_stream {
  uint32_t pixels;
  uint32_t row_spacing_lines;
  uint32_t ring_lines;
  uint64_t lines_pushed;
  float* dark;
  float* white;
  float* flat_fielded_ring;
  char* faul_pixs_dump_copy_or_null;
  size_t faul_pixs_dump_length_bytes;
  ft_defects user_defects_copy;
  bool has_user_defects;
  int32_t window_first_pixel;
  int32_t bin;
};

void ft_close_stream(ft_stream* stream_or_null) {
  ft_stream* stream = stream_or_null;
  if(stream == NULL) return;
  free(stream->dark);
  free(stream->white);
  free(stream->flat_fielded_ring);
  free(stream->faul_pixs_dump_copy_or_null);
  free(stream);
}

static float* get_ring_line(const ft_stream* stream, uint64_t raw_line,
                            size_t line_values) {
  return stream->flat_fielded_ring +
         (size_t)(raw_line % stream->ring_lines) * line_values;
}

ft_stream* ft_open_stream(uint32_t pixels, const uint16_t* calibration_raw,
                          uint32_t calibration_lines,
                          const char* faul_pixs_dump_or_null,
                          size_t faul_pixs_dump_length_bytes,
                          const ft_develop_options* options_crop_ignored,
                          ft_err* error) {
  const ft_develop_options* options = options_crop_ignored;
  if(pixels < 1 || options->bin < 1 || options->bin > MAX_BIN) {
    ft_fail(error, "stream: bad geometry (%u px, bin %d)", (unsigned)pixels,
            (int)options->bin);
    return NULL;
  }
  ft_stream* stream = calloc(1, sizeof *stream);
  if(stream == NULL) {
    ft_fail(error, "stream: out of memory");
    return NULL;
  }
  size_t line_values = (size_t)pixels * 3;
  stream->pixels = pixels;
  stream->row_spacing_lines =
    FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / (uint32_t)options->bin;
  stream->ring_lines = 2 * stream->row_spacing_lines + 1;
  stream->window_first_pixel = options->window_first_pixel;
  stream->bin = options->bin;
  if(options->user_defects_or_null != NULL) {
    stream->user_defects_copy = *options->user_defects_or_null;
    stream->has_user_defects = true;
  }
  stream->dark = malloc(line_values * sizeof *stream->dark);
  stream->white = malloc(line_values * sizeof *stream->white);
  stream->flat_fielded_ring = malloc(
    line_values * stream->ring_lines * sizeof *stream->flat_fielded_ring);
  bool wants_dump =
    faul_pixs_dump_or_null != NULL && faul_pixs_dump_length_bytes > 0;
  if(wants_dump) {
    stream->faul_pixs_dump_copy_or_null = malloc(faul_pixs_dump_length_bytes);
    if(stream->faul_pixs_dump_copy_or_null != NULL) {
      memcpy(stream->faul_pixs_dump_copy_or_null, faul_pixs_dump_or_null,
             faul_pixs_dump_length_bytes);
      stream->faul_pixs_dump_length_bytes = faul_pixs_dump_length_bytes;
    }
  }
  if(stream->dark == NULL ||
     stream->white == NULL ||
     stream->flat_fielded_ring == NULL ||
     (wants_dump && stream->faul_pixs_dump_copy_or_null == NULL)) {
    ft_fail(error, "stream: out of memory");
    goto fail;
  }
  if(ft_split_calibration(calibration_raw, calibration_lines, pixels,
                          stream->dark, stream->white, error) != 0) {
    goto fail;
  }
  /* check the defect lists once here, on a scratch line */
  if(ft_repair_defects(
       stream->flat_fielded_ring, 1, pixels,
       stream->faul_pixs_dump_copy_or_null, stream->faul_pixs_dump_length_bytes,
       stream->has_user_defects ? &stream->user_defects_copy : NULL,
       stream->window_first_pixel, stream->bin, error) != 0) {
    goto fail;
  }
  return stream;

fail:
  ft_close_stream(stream);
  return NULL;
}

uint32_t ft_get_stream_row_spacing_lines(const ft_stream* stream) {
  return stream->row_spacing_lines;
}

int32_t ft_push_stream_line(ft_stream* stream, const uint16_t* raw,
                            float* output_when_ready, ft_err* error) {
  float* output = output_when_ready;
  size_t line_values = (size_t)stream->pixels * 3;
  uint64_t line = stream->lines_pushed;
  uint64_t offset = stream->row_spacing_lines;

  float* newest = get_ring_line(stream, line, line_values);
  ft_apply_flat_field(raw, 1, stream->pixels, stream->dark, stream->white,
                      newest);
  if(ft_repair_defects(
       newest, 1, stream->pixels, stream->faul_pixs_dump_copy_or_null,
       stream->faul_pixs_dump_length_bytes,
       stream->has_user_defects ? &stream->user_defects_copy : NULL,
       stream->window_first_pixel, stream->bin, error) != 0) {
    return -1;
  }
  stream->lines_pushed++;
  if(line < 2 * offset) return 0;

  const float* red = newest;
  const float* green = get_ring_line(stream, line - offset, line_values);
  const float* blue = get_ring_line(stream, line - 2 * offset, line_values);
  for(size_t pixel = 0; pixel < stream->pixels; pixel++) {
    output[pixel * 3 + 0] = red[pixel * 3 + 0];
    output[pixel * 3 + 1] = green[pixel * 3 + 1];
    output[pixel * 3 + 2] = blue[pixel * 3 + 2];
  }
  return 1;
}
