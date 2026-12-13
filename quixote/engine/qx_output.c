/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_output.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_develop.h"
#include "ft_dng.h"
#include "ft_dng_stream.h"
#include "ft_endian.h"
#include "ft_flatfield.h"
#include "ft_geom.h"
#include "ft_icc.h"
#include "ft_jpeg.h"
#include "ft_nr_stream.h"
#include "ft_resize.h"
#include "ft_scan_cut.h"
#include "ft_scan_plan.h"
#include "ft_scan_request.h"
#include "qx_box_average.h"
#include "qx_develop.h"
#include "qx_flat.h"
#include "qx_meta.h"

#define RAW_BYTES_PER_PIXEL 6
#define DNG_SAMPLE_FULL_SCALE 65535.0f
#define THUMB_FILE_FIRST_CAPACITY_BYTES 16384

struct qx_output_jpeg {
  int frame;
  int rgb_row_offset_lines;
  qx_flat flat;
  long first_row, row_count;
  int first_column, column_count;
  long raw_lines_seen;
  long rows_printed;
  float *flat_line, *line_ring, *row;
  float* band;
  uint32_t rows_in_band;
  int16_t* band_coefficients;
  qx_develop* develop;
  qx_frame_print print;
  ft_recipe recipe;
  ft_print_render* print_render;
  ft_jpeg_stream* jpeg_stream;
  char text[QX_OUTPUT_TEXT_BYTES];
  int thumb_width, thumb_height;
  double* thumb_row_sums;
  double* thumb_column_sums_by_row;
  long thumb_frame_rows_summed;
  uint32_t* thumb_column_of_column;
  int* frame_columns_per_thumb_column;
  float* thumb_row_average;
  unsigned char* thumb_row_bytes;
  ft_jpeg_stream* thumb_jpeg_stream;
  unsigned char* thumb_file;
  size_t thumb_file_length, thumb_file_capacity;
  int has_noise_profile;
  double noise_profile[6];
  ft_look_detail noise_reduction;
  ft_nr_stream noise_stream;
  void* noise_stream_memory;
  qx_box_average* balance_boxes;
  double render_ppi;
  int render_thumb_long_edge;
  const ft_output* srgb;
  qx_out* reply;
};

struct qx_output_dng {
  int frame;
  ft_flatfield flatfield;
  void* flatfield_core;
  void* flatfield_ring;
  ft_dng_stream dng;
  long first_row, first_column, row_count, column_count;
  long aligned_rows_out, rows_out;
  ft_sha256_state digest_of_bytes_out;
  uint64_t bytes_out;
};

static int32_t fail_because(ft_err* error_or_null, const ft_err* cause) {
  return ft_fail(error_or_null, "%s", cause->message);
}

static void free_the_band(qx_output_jpeg* j) {
  free(j->band);
  free(j->band_coefficients);
  free(j->thumb_column_sums_by_row);
  j->band = NULL;
  j->band_coefficients = NULL;
  j->thumb_column_sums_by_row = NULL;
}

static void jpeg_free(qx_output_jpeg* j) {
  if(!j) return;
  qx_flat_free(&j->flat);
  free(j->flat_line);
  free(j->line_ring);
  free(j->row);
  free_the_band(j);
  qx_develop_close(j->develop);
  ft_free_print_render(j->print_render);
  ft_free_jpeg_stream(j->jpeg_stream);
  free(j->thumb_row_sums);
  free(j->thumb_column_of_column);
  free(j->frame_columns_per_thumb_column);
  free(j->thumb_row_average);
  free(j->thumb_row_bytes);
  ft_free_jpeg_stream(j->thumb_jpeg_stream);
  free(j->thumb_file);
  free(j->noise_stream_memory);
  if(j->balance_boxes) qx_box_average_free(j->balance_boxes);
  free(j->balance_boxes);
  free(j);
}

static void dng_free(qx_output_dng* d) {
  if(!d) return;
  free(d->flatfield_core);
  free(d->flatfield_ring);
  free(d);
}

void qx_output_free(qx_output* output) {
  int i;
  for(i = 0; i < FT_MAX_FRAMES_PER_STRIP; i++) {
    jpeg_free(output->jpegs[i]);
    output->jpegs[i] = NULL;
    dng_free(output->dngs[i]);
    output->dngs[i] = NULL;
  }
  qx_output_render_abort(output);
}

static int32_t jpeg_sink_to_reply(void* context, const uint8_t* bytes,
                                  size_t length) {
  qx_output_jpeg* j = context;
  return qx_out_append_bytes(j->reply, bytes, length, NULL);
}

static int32_t thumb_sink_to_file(void* context, const uint8_t* bytes,
                                  size_t length) {
  qx_output_jpeg* j = context;
  if(j->thumb_file_length + length > j->thumb_file_capacity) {
    size_t capacity = j->thumb_file_capacity ? j->thumb_file_capacity
                                             : THUMB_FILE_FIRST_CAPACITY_BYTES;
    unsigned char* grown;
    while(capacity < j->thumb_file_length + length) capacity *= 2;
    grown = realloc(j->thumb_file, capacity);
    if(!grown) return -1;
    j->thumb_file = grown;
    j->thumb_file_capacity = capacity;
  }
  memcpy(j->thumb_file + j->thumb_file_length, bytes, length);
  j->thumb_file_length += length;
  return 0;
}

static int64_t thumb_column_of(const qx_output_jpeg* j, int64_t frame_column) {
  return frame_column * j->thumb_width / j->column_count;
}

static int32_t thumb_begin(qx_output_jpeg* j, int long_edge,
                           const ft_jpeg_settings* frame_settings,
                           ft_err* error_or_null) {
  ft_jpeg_settings set = *frame_settings;
  uint32_t width = (uint32_t)j->column_count, height = (uint32_t)j->row_count;
  long long_side =
    j->column_count > j->row_count ? (long)j->column_count : j->row_count;
  ft_err e;
  int c;
  if(long_edge < long_side)
    ft_get_resized_size((uint32_t)j->column_count, (uint32_t)j->row_count,
                        (double)long_edge / long_side, &width, &height);
  j->thumb_width = (int)width;
  j->thumb_height = (int)height;
  j->thumb_row_sums = calloc((size_t)width * 3, sizeof *j->thumb_row_sums);
  j->thumb_column_of_column =
    malloc((size_t)j->column_count * sizeof *j->thumb_column_of_column);
  j->frame_columns_per_thumb_column =
    calloc(width, sizeof *j->frame_columns_per_thumb_column);
  j->thumb_row_average =
    malloc((size_t)width * 3 * sizeof *j->thumb_row_average);
  j->thumb_row_bytes = malloc((size_t)width * 3);
  if(!j->thumb_row_sums ||
     !j->thumb_column_of_column ||
     !j->frame_columns_per_thumb_column ||
     !j->thumb_row_average ||
     !j->thumb_row_bytes)
    return ft_fail(error_or_null, "out of memory");
  for(c = 0; c < j->column_count; c++) {
    j->thumb_column_of_column[c] = (uint32_t)thumb_column_of(j, c);
    j->frame_columns_per_thumb_column[j->thumb_column_of_column[c]]++;
  }
  set.comment = NULL;
  set.ppi = frame_settings->ppi * j->thumb_width / j->column_count;
  if(ft_begin_jpeg_stream(width, height, &set, thumb_sink_to_file, j,
                          &j->thumb_jpeg_stream, &e))
    return fail_because(error_or_null, &e);
  return 0;
}

static int32_t thumb_add(qx_output_jpeg* j, long frame_row,
                         const double* column_sums, ft_err* error_or_null) {
  long thumb_row = (long)((int64_t)frame_row * j->thumb_height / j->row_count);
  long next_frame_row_thumb_row =
    (long)((int64_t)(frame_row + 1) * j->thumb_height / j->row_count);
  size_t n = (size_t)j->thumb_width * 3, c;
  ft_err e;
  for(c = 0; c < n; c++) j->thumb_row_sums[c] += column_sums[c];
  j->thumb_frame_rows_summed++;
  if(frame_row + 1 < j->row_count && next_frame_row_thumb_row == thumb_row)
    return 0;
  for(c = 0; c < n; c++) {
    double count = (double)j->thumb_frame_rows_summed *
                   j->frame_columns_per_thumb_column[c / 3];
    j->thumb_row_average[c] = (float)(j->thumb_row_sums[c] / count);
    j->thumb_row_sums[c] = 0;
  }
  j->thumb_frame_rows_summed = 0;
  ft_apply_output(j->srgb, j->thumb_row_average, j->thumb_row_average,
                  (size_t)j->thumb_width);
  ft_quantise_output8(j->thumb_row_average, j->thumb_row_bytes,
                      (size_t)j->thumb_width,
                      (size_t)thumb_row * (size_t)j->thumb_width);
  if(ft_push_jpeg_rows(j->thumb_jpeg_stream, j->thumb_row_bytes, 1, &e))
    return fail_because(error_or_null, &e);
  return 0;
}

static const int EXIF_ORIENTATION_MATRICES[9][4] = {
  {1, 0, 0, 1}, {1, 0, 0, 1},  {-1, 0, 0, 1},  {-1, 0, 0, -1}, {1, 0, 0, -1},
  {0, 1, 1, 0}, {0, -1, 1, 0}, {0, -1, -1, 0}, {0, 1, -1, 0}};

uint32_t qx_output_exif_orientation_after_turn(uint16_t stored_orientation,
                                               int32_t clockwise_degrees) {
  static const int TURNS_CLOCKWISE[4][4] = {
    {1, 0, 0, 1}, {0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}};
  const int* t = TURNS_CLOCKWISE[((clockwise_degrees / 90) % 4 + 4) % 4];
  const int* s =
    EXIF_ORIENTATION_MATRICES[stored_orientation >= 1 && stored_orientation <= 8
                                ? stored_orientation
                                : 1];
  int turned[4] = {t[0] * s[0] + t[1] * s[2], t[0] * s[1] + t[1] * s[3],
                   t[2] * s[0] + t[3] * s[2], t[2] * s[1] + t[3] * s[3]};
  uint32_t orientation;
  for(orientation = 1; orientation <= 8; orientation++)
    if(memcmp(EXIF_ORIENTATION_MATRICES[orientation], turned, sizeof turned) ==
       0)
      return orientation;
  return 1;
}

static uint32_t exif_orientation_for_turn(int32_t clockwise_degrees) {
  return qx_output_exif_orientation_after_turn(
    FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES, clockwise_degrees);
}

static int is_noise_reduction_on(const qx_output_jpeg* j) {
  return j->has_noise_profile && j->noise_reduction.nr_sensor_sigmas > 0;
}

static int32_t open_frame_jpeg(qx_output_jpeg* j, const qx_frame_print* print,
                               double ppi, int thumb_long_edge,
                               ft_err* error_or_null) {
  static const ft_look_detail no_detail;
  const ft_emulsion* emulsion;
  ft_jpeg_settings set;
  ft_print_auto automatic;
  unsigned char* icc;
  ft_err e;
  int len;
  int32_t status = 0;
  j->print = *print;
  emulsion = qx_frame_print_emulsion(&j->print);
  j->noise_reduction = j->print.detail;
  j->row = malloc((size_t)j->column_count * 3 * sizeof *j->row);
  icc = malloc(FT_ICC_MAX_BYTES);
  if(!j->row || !icc) {
    free(icc);
    return ft_fail(error_or_null, "out of memory");
  }
  if(ft_make_print_recipe(emulsion, &j->print.balance_roll,
                          &j->print.balance_frame, j->print.clicks, &j->recipe,
                          &automatic, NULL, &e))
    status = fail_because(error_or_null, &e);
  if(!status) {
    len = ft_format_frame_print_text(
      j->text, sizeof j->text, emulsion, j->frame, j->print.clicks, &automatic,
      &j->recipe, is_noise_reduction_on(j) ? &j->noise_reduction : &no_detail);
    if(j->print.clockwise_degrees && len >= 0 && len < (int)sizeof j->text)
      len += snprintf(j->text + len, sizeof j->text - (size_t)len,
                      "rotate=%d\n", (int)j->print.clockwise_degrees);
    if(len < 0 || len >= (int)sizeof j->text)
      status = ft_fail(error_or_null, "print text too long");
  }
  if(!status) {
    ft_init_jpeg_settings(&set);
    set.ppi = ppi;
    set.icc_profile = icc;
    set.icc_profile_length =
      ft_build_icc_profile(FT_SPACE_SRGB, icc, FT_ICC_MAX_BYTES);
    set.comment = j->text;
    set.orientation = exif_orientation_for_turn(j->print.clockwise_degrees);
    qx_out_clear(j->reply);
    if(ft_begin_jpeg_stream((uint32_t)j->column_count, (uint32_t)j->row_count,
                            &set, jpeg_sink_to_reply, j, &j->jpeg_stream, &e))
      status = fail_because(error_or_null, &e);
  }
  if(!status && thumb_long_edge > 0)
    status = thumb_begin(j, thumb_long_edge, &set, error_or_null);
  free(icc);
  return status;
}

int32_t qx_output_jpeg_begin(qx_output* output, int32_t frame,
                             const qx_output_window* window,
                             const char* defects_or_null, size_t defects_length,
                             const qx_frame_print* print, const ft_output* srgb,
                             int32_t thumb_long_edge, qx_out* reply,
                             ft_err* error_or_null) {
  static ft_scan_metadata m;
  static ft_defects defects;
  int64_t box[FT_FRAME_BOX_COUNT];
  qx_output_jpeg* j;
  ft_err e;
  int slot;
  int32_t status;
  size_t row;

  if(thumb_long_edge < 0)
    return ft_fail(error_or_null, "jpeg: a thumb's long edge is >= 0");
  if(ft_parse_scan_metadata(window->meta, window->meta_length, &m, &e))
    return fail_because(error_or_null, &e);
  if(defects_or_null &&
     ft_parse_defects(defects_or_null, defects_length, &defects, &e))
    return fail_because(error_or_null, &e);
  if(ft_locate_scan_frame(&m, (uint32_t)frame, box, &e))
    return fail_because(error_or_null, &e);
  row = (size_t)m.pixels_per_line * RAW_BYTES_PER_PIXEL;
  if(!window->calibration ||
     window->calibration_bytes % row ||
     !(window->calibration_bytes / row))
    return ft_fail(error_or_null, "jpeg: no calibration of whole lines");
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP; slot++) {
    if(output->jpegs[slot] && output->jpegs[slot]->frame == frame)
      return ft_fail(error_or_null, "jpeg: that frame is open already");
  }
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP && output->jpegs[slot]; slot++);
  if(slot == FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(error_or_null, "jpeg: too many frames open");
  j = calloc(1, sizeof *j);
  if(!j) return ft_fail(error_or_null, "out of memory");
  j->srgb = srgb;
  j->reply = reply;
  j->frame = frame;
  j->flat.pixels_per_line = m.pixels_per_line;
  j->flat.first_pixel = (long)m.first_output_pixel_across;
  j->flat.bin = m.bin;
  j->rgb_row_offset_lines = FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / m.bin;
  j->first_row = (long)box[FT_FRAME_BOX_FIRST_ALIGNED_ROW];
  j->row_count = (long)box[FT_FRAME_BOX_ROWS];
  j->first_column = (int)box[FT_FRAME_BOX_FIRST_COLUMN];
  j->column_count = (int)box[FT_FRAME_BOX_COLUMNS];
  j->flat_line =
    malloc((size_t)j->flat.pixels_per_line * 3 * sizeof *j->flat_line);
  j->line_ring = malloc((size_t)(2 * j->rgb_row_offset_lines + 1) *
                        j->column_count *
                        3 *
                        sizeof *j->line_ring);
  if(!j->flat_line || !j->line_ring) {
    jpeg_free(j);
    return ft_fail(error_or_null, "out of memory");
  }
  status =
    qx_flat_begin(&j->flat, window->calibration,
                  window->calibration_bytes / row, window->faulty_text_or_null,
                  window->faulty_text_or_null ? window->faulty_text_length : 0,
                  error_or_null);
  if(!status &&
     qx_flat_add_defects(&j->flat, defects_or_null ? &defects : NULL, NULL))
    status =
      ft_fail(error_or_null, "jpeg: too many faulty pixels in a channel");
  j->has_noise_profile = qx_flat_has_noise_profile(
    window->calibration, window->calibration_bytes / row,
    (int64_t)m.pixels_per_line, j->noise_profile);
  if(!status)
    status = open_frame_jpeg(j, print, m.ppi, thumb_long_edge, error_or_null);
  if(status) {
    jpeg_free(j);
    return -1;
  }
  output->jpegs[slot] = j;
  return slot + 1;
}

static qx_output_jpeg* jpeg_at(qx_output* output, int32_t handle,
                               ft_err* error_or_null) {
  if(handle < 1 ||
     handle > FT_MAX_FRAMES_PER_STRIP ||
     !output->jpegs[handle - 1]) {
    ft_fail(error_or_null, "jpeg: no such handle");
    return NULL;
  }
  return output->jpegs[handle - 1];
}

static int32_t open_develop(qx_output_jpeg* j, ft_err* error_or_null) {
  qx_develop_frame frame;
  ft_err e;
  ft_free_print_render(j->print_render);
  j->print_render = ft_new_print_render();
  if(!j->print_render) return ft_fail(error_or_null, "out of memory");
  if(ft_compile_print(qx_frame_print_emulsion(&j->print), &j->recipe,
                      j->print_render, &e))
    return fail_because(error_or_null, &e);
  frame.print = j->print_render;
  frame.output = j->srgb;
  frame.jpeg_tables =
    ft_get_jpeg_block_tables_matching_the_headers(j->jpeg_stream);
  frame.width = (uint32_t)j->column_count;
  frame.height = (uint32_t)j->row_count;
  frame.thumb_width_or_0_without_thumbnail =
    j->thumb_jpeg_stream ? (uint32_t)j->thumb_width : 0;
  frame.thumb_column_of_each_frame_column = j->thumb_column_of_column;
  j->develop = qx_develop_open(&frame, &e);
  if(!j->develop) return fail_because(error_or_null, &e);
  return 0;
}

static int32_t develop_band_emptying_it_even_when_it_fails(
  qx_output_jpeg* j, ft_err* error_or_null) {
  uint32_t rows = j->rows_in_band, row;
  long first_row = j->rows_printed - (long)rows;
  ft_err e;
  j->rows_in_band = 0;
  if(!j->develop && open_develop(j, error_or_null)) return -1;
  if(qx_develop_band(j->develop, j->band, rows, (uint32_t)first_row,
                     j->band_coefficients, j->thumb_column_sums_by_row, &e) ||
     ft_push_jpeg_coefficients(
       j->jpeg_stream, j->band_coefficients,
       (rows + FT_JPEG_BLOCK_SIDE - 1) / FT_JPEG_BLOCK_SIDE, &e))
    return fail_because(error_or_null, &e);
  for(row = 0; j->thumb_jpeg_stream && row < rows; row++)
    if(thumb_add(
         j, first_row + (long)row,
         j->thumb_column_sums_by_row + (size_t)row * (size_t)j->thumb_width * 3,
         error_or_null))
      return -1;
  return 0;
}

static int32_t allocate_the_band_at_the_first_row_as_scans_open_frames_early(
  qx_output_jpeg* j, ft_err* error_or_null) {
  size_t row_values = (size_t)j->column_count * 3;
  j->band = malloc(QX_DEVELOP_BAND_ROWS * row_values * sizeof *j->band);
  j->band_coefficients =
    malloc(qx_develop_band_int16_coefficient_count((uint32_t)j->column_count) *
           sizeof *j->band_coefficients);
  if(j->thumb_jpeg_stream)
    j->thumb_column_sums_by_row = malloc(QX_DEVELOP_BAND_ROWS *
                                         (size_t)j->thumb_width *
                                         3 *
                                         sizeof *j->thumb_column_sums_by_row);
  if(!j->band ||
     !j->band_coefficients ||
     (j->thumb_jpeg_stream && !j->thumb_column_sums_by_row)) {
    free_the_band(j);
    return ft_fail(error_or_null, "out of memory");
  }
  return 0;
}

static int32_t print_row_into_jpeg(qx_output_jpeg* j, const float* row,
                                   ft_err* error_or_null) {
  size_t row_values = (size_t)j->column_count * 3;
  if(!j->band && allocate_the_band_at_the_first_row_as_scans_open_frames_early(
                   j, error_or_null))
    return -1;
  memcpy(j->band + j->rows_in_band * row_values, row,
         row_values * sizeof *j->band);
  j->rows_in_band++;
  j->rows_printed++;
  if(j->rows_in_band < QX_DEVELOP_BAND_ROWS && j->rows_printed < j->row_count)
    return 0;
  if(develop_band_emptying_it_even_when_it_fails(j, error_or_null)) return -1;
  if(j->rows_printed == j->row_count) {
    qx_develop_close(j->develop);
    j->develop = NULL;
    ft_free_print_render(j->print_render);
    j->print_render = NULL;
    free_the_band(j);
  }
  return 0;
}

typedef struct noise_reduced_row_target {
  qx_output_jpeg* j;
  ft_err* error_or_null;
  int is_failed;
} noise_reduced_row_target;

static int32_t print_reduced(void* context, const float* row) {
  noise_reduced_row_target* t = context;
  if(print_row_into_jpeg(t->j, row, t->error_or_null) == 0) return 0;
  t->is_failed = 1;
  return -1;
}

static int32_t reduce_then_print_row(qx_output_jpeg* j, ft_err* error_or_null) {
  noise_reduced_row_target t = {j, error_or_null, 0};
  if(!is_noise_reduction_on(j))
    return print_row_into_jpeg(j, j->row, error_or_null);
  if(!j->noise_stream_memory) {
    j->noise_stream_memory =
      malloc(ft_get_nr_stream_bytes((uint32_t)j->column_count));
    if(!j->noise_stream_memory) return ft_fail(error_or_null, "out of memory");
    ft_begin_nr_stream(&j->noise_stream, (uint32_t)j->column_count,
                       (uint32_t)j->row_count, j->noise_profile,
                       j->noise_reduction.nr_sensor_sigmas,
                       j->noise_reduction.nr_sensor_sigmas *
                         j->noise_reduction.nr_chroma_times_sensor,
                       j->noise_stream_memory);
  }
  if(ft_push_nr_stream_row(&j->noise_stream, j->row, print_reduced, &t))
    return t.is_failed
             ? -1
             : ft_fail(error_or_null, "noise reduction: a row past the frame");
  if(j->rows_printed == j->row_count) {
    free(j->noise_stream_memory);
    j->noise_stream_memory = NULL;
  }
  return 0;
}

static int32_t print_aligned_row(qx_output_jpeg* j, long aligned_row,
                                 ft_err* error_or_null) {
  size_t s = (size_t)(2 * j->rgb_row_offset_lines + 1),
         n = (size_t)j->column_count * 3, c;
  const float* red =
    j->line_ring +
    (size_t)((aligned_row + 2 * j->rgb_row_offset_lines) % (long)s) * n;
  const float* green =
    j->line_ring +
    (size_t)((aligned_row + j->rgb_row_offset_lines) % (long)s) * n;
  const float* blue = j->line_ring + (size_t)(aligned_row % (long)s) * n;
  for(c = 0; c < n; c += 3) {
    j->row[c] = red[c];
    j->row[c + 1] = green[c + 1];
    j->row[c + 2] = blue[c + 2];
  }
  return reduce_then_print_row(j, error_or_null);
}

int32_t qx_output_jpeg_lines(qx_output* output, int32_t handle,
                             const uint16_t* raw, size_t raw_bytes,
                             qx_out* reply, ft_err* error_or_null) {
  qx_output_jpeg* j = jpeg_at(output, handle, error_or_null);
  size_t row, lines, i;
  if(!j) return -1;
  j->reply = reply;
  row = (size_t)j->flat.pixels_per_line * 3;
  if(raw_bytes % (row * 2))
    return ft_fail(error_or_null, "jpeg: not whole lines");
  lines = raw_bytes / (row * 2);
  qx_out_clear(reply);
  for(i = 0; i < lines && j->rows_printed < j->row_count; i++) {
    long l = j->raw_lines_seen++, a = l - 2 * j->rgb_row_offset_lines;
    if(l < j->first_row) continue;
    if(qx_flat_flatten_lines(&j->flat, raw + i * row, 1, j->flat_line))
      return ft_fail(error_or_null, "out of memory");
    memcpy(j->line_ring + (size_t)(l % (2 * j->rgb_row_offset_lines + 1)) *
                            j->column_count *
                            3,
           j->flat_line + (size_t)j->first_column * 3,
           (size_t)j->column_count * 3 * sizeof *j->flat_line);
    if(a >= j->first_row && print_aligned_row(j, a, error_or_null)) return -1;
  }
  return (int32_t)(j->row_count - j->rows_printed);
}

static int32_t finish_jpeg_and_thumb(qx_output_jpeg* j,
                                     char text_out[QX_OUTPUT_TEXT_BYTES],
                                     ft_err* error_or_null) {
  ft_err e;
  size_t jpeg_bytes = 0;
  int32_t status = 0;
  qx_out_clear(j->reply);
  if(ft_end_jpeg_stream(j->jpeg_stream, &e)) {
    status = fail_because(error_or_null, &e);
  } else if(j->thumb_jpeg_stream &&
            ft_end_jpeg_stream(j->thumb_jpeg_stream, &e)) {
    status = fail_because(error_or_null, &e);
  } else {
    jpeg_bytes = j->reply->length;
    if(j->thumb_file_length &&
       qx_out_append_bytes(j->reply, j->thumb_file, j->thumb_file_length,
                           NULL)) {
      status = ft_fail(error_or_null, "out of memory");
    }
    snprintf(text_out, QX_OUTPUT_TEXT_BYTES, "%s", j->text);
  }
  return status ? status : (int32_t)jpeg_bytes;
}

int32_t qx_output_jpeg_end(qx_output* output, int32_t handle,
                           char text_out[QX_OUTPUT_TEXT_BYTES], qx_out* reply,
                           ft_err* error_or_null) {
  qx_output_jpeg* j = jpeg_at(output, handle, error_or_null);
  int32_t status;
  if(!j) return -1;
  j->reply = reply;
  status = finish_jpeg_and_thumb(j, text_out, error_or_null);
  qx_output_jpeg_abort(output, handle, NULL);
  return status;
}

int32_t qx_output_jpeg_abort(qx_output* output, int32_t handle,
                             ft_err* error_or_null) {
  qx_output_jpeg* j = jpeg_at(output, handle, error_or_null);
  if(!j) return -1;
  jpeg_free(j);
  output->jpegs[handle - 1] = NULL;
  return 0;
}

int32_t qx_output_copy_dng_description_and_date(
  const char* description, size_t description_length, const char* date_time,
  size_t date_time_length, char text[FT_DNG_STREAM_DESCRIPTION_MAX],
  char stamp[QX_OUTPUT_DNG_DATE_TIME_BYTES], ft_err* error_or_null) {
  if(description_length >= FT_DNG_STREAM_DESCRIPTION_MAX)
    return ft_fail(error_or_null, "dng: description too long");
  if(date_time_length != 0 &&
     date_time_length != QX_OUTPUT_DNG_DATE_TIME_BYTES - 1)
    return ft_fail(error_or_null, "dng: the date is YYYY:MM:DD HH:MM:SS");
  if(description_length) memcpy(text, description, description_length);
  text[description_length] = 0;
  if(date_time_length) memcpy(stamp, date_time, date_time_length);
  stamp[date_time_length] = 0;
  return 0;
}

int32_t qx_output_dng_begin(qx_output* output, int32_t frame,
                            const qx_output_window* window,
                            const char* description, size_t description_length,
                            const char* date_time, size_t date_time_length,
                            int32_t clockwise_degrees,
                            char text_out[QX_OUTPUT_TEXT_BYTES], qx_out* reply,
                            ft_err* error_or_null) {
  static ft_scan_metadata m;
  char text[FT_DNG_STREAM_DESCRIPTION_MAX],
    stamp[QX_OUTPUT_DNG_DATE_TIME_BYTES];
  const unsigned char* cb =
    (const unsigned char*)(const void*)window->calibration;
  ft_dng_stream_info info;
  double profile[6];
  int64_t box[FT_FRAME_BOX_COUNT];
  long px, x, bin, ppi, lines;
  size_t row, core_n, ring_n, at, hl;
  qx_output_dng* d;
  ft_err e;
  int slot;
  int32_t status = 0;

  if(qx_output_copy_dng_description_and_date(description, description_length,
                                             date_time, date_time_length, text,
                                             stamp, error_or_null))
    return -1;
  if(frame == QX_OUTPUT_WHOLE_WINDOW_FRAME) {
    px = (long)qx_meta_whole_number_or_minus1(window->meta, window->meta_length,
                                              "px");
    x = (long)qx_meta_whole_number_or_minus1(window->meta, window->meta_length,
                                             "x");
    bin = (long)qx_meta_whole_number_or_minus1(window->meta,
                                               window->meta_length, "bin");
    ppi = (long)qx_meta_whole_number_or_minus1(window->meta,
                                               window->meta_length, "ppi");
    lines = (long)qx_meta_whole_number_or_minus1(window->meta,
                                                 window->meta_length, "lines");
    if(px < 1 || x < 0 || bin < 1 || ppi < 1 || lines < 1)
      return ft_fail(error_or_null,
                     "dng: the window's px, x, bin, ppi and lines");
    box[FT_FRAME_BOX_FIRST_ALIGNED_ROW] = 0;
    box[FT_FRAME_BOX_FIRST_COLUMN] = 0;
    box[FT_FRAME_BOX_ROWS] =
      lines - 2 * (FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / bin);
    box[FT_FRAME_BOX_COLUMNS] = px;
    if(box[FT_FRAME_BOX_ROWS] < 1)
      return ft_fail(error_or_null, "dng: no rows after the realign");
  } else {
    if(ft_parse_scan_metadata(window->meta, window->meta_length, &m, &e))
      return fail_because(error_or_null, &e);
    if(ft_locate_scan_frame(&m, (uint32_t)frame, box, &e))
      return fail_because(error_or_null, &e);
    px = m.pixels_per_line;
    x = (long)m.first_output_pixel_across;
    bin = m.bin;
    ppi = lround(m.ppi);
  }
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP; slot++) {
    if(output->dngs[slot] && output->dngs[slot]->frame == frame)
      return ft_fail(error_or_null, "dng: that frame is open already");
  }
  for(slot = 0; slot < FT_MAX_FRAMES_PER_STRIP && output->dngs[slot]; slot++);
  if(slot == FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(error_or_null, "dng: too many frames open");
  row = (size_t)px * RAW_BYTES_PER_PIXEL;
  if(!window->calibration ||
     window->calibration_bytes % row ||
     !(window->calibration_bytes / row))
    return ft_fail(error_or_null, "dng: no calibration of whole lines");
  core_n = ft_flatfield_core_bytes((uint32_t)px, (uint32_t)bin);
  ring_n = ft_flatfield_ring_bytes((uint32_t)px, (uint32_t)bin);
  if(!core_n || !ring_n)
    return ft_fail(error_or_null, "dng: the window's px or bin");
  d = calloc(1, sizeof *d);
  if(!d) return ft_fail(error_or_null, "out of memory");
  d->frame = frame;
  d->first_row = (long)box[FT_FRAME_BOX_FIRST_ALIGNED_ROW];
  d->first_column = (long)box[FT_FRAME_BOX_FIRST_COLUMN];
  d->row_count = (long)box[FT_FRAME_BOX_ROWS];
  d->column_count = (long)box[FT_FRAME_BOX_COLUMNS];
  d->flatfield_core = malloc(core_n);
  d->flatfield_ring = malloc(ring_n);
  if(!d->flatfield_core || !d->flatfield_ring)
    status = ft_fail(error_or_null, "out of memory");
  if(!status && ft_flatfield_init(&d->flatfield, d->flatfield_core, core_n,
                                  d->flatfield_ring, ring_n, (uint32_t)px,
                                  (uint32_t)bin, (int32_t)x, &e))
    status = fail_because(error_or_null, &e);
  if(!status && window->faulty_text_or_null)
    ft_flatfield_faulty_pixels(&d->flatfield,
                               (const uint8_t*)window->faulty_text_or_null,
                               (uint32_t)window->faulty_text_length);
  for(at = 0; !status && at < window->calibration_bytes; at += row) {
    if(ft_flatfield_calibration_line(&d->flatfield, cb + at, (uint32_t)row, &e))
      status = fail_because(error_or_null, &e);
  }
  if(!status && ft_flatfield_calibration_done(&d->flatfield, &e))
    status = fail_because(error_or_null, &e);
  if(!status) {
    info.width = (uint32_t)d->column_count;
    info.height = (uint32_t)d->row_count;
    info.ppi = (uint32_t)ppi;
    info.description_or_empty = text;
    info.date_time_exif_or_empty = stamp;
    info.orientation = (uint16_t)exif_orientation_for_turn(clockwise_degrees);
    info.noise_profile_or_null =
      qx_flat_has_noise_profile(window->calibration,
                                window->calibration_bytes / row, (int64_t)px,
                                profile)
        ? profile
        : NULL;
    if(ft_dng_stream_init(&d->dng, &info, &e))
      status = fail_because(error_or_null, &e);
  }
  if(!status) {
    hl = ft_dng_stream_header_length(&d->dng);
    qx_out_clear(reply);
    if(qx_out_reserve_more(reply, hl, NULL)) {
      status = ft_fail(error_or_null, "out of memory");
    } else {
      ft_dng_stream_read_header(&d->dng, 0, reply->bytes, (uint32_t)hl);
      qx_out_set_length(reply, hl);
      ft_sha256_begin(&d->digest_of_bytes_out);
      ft_sha256_add(&d->digest_of_bytes_out, reply->bytes, hl);
      d->bytes_out = hl;
    }
  }
  if(status) {
    dng_free(d);
    return -1;
  }
  snprintf(text_out, QX_OUTPUT_TEXT_BYTES, "box=%ld %ld %ld %ld\nppi=%ld\n",
           d->first_row, d->first_column, d->row_count, d->column_count, ppi);
  output->dngs[slot] = d;
  return slot + 1;
}

static qx_output_dng* dng_at(qx_output* output, int32_t handle,
                             ft_err* error_or_null) {
  if(handle < 1 ||
     handle > FT_MAX_FRAMES_PER_STRIP ||
     !output->dngs[handle - 1]) {
    ft_fail(error_or_null, "dng: no such handle");
    return NULL;
  }
  return output->dngs[handle - 1];
}

int32_t qx_output_dng_lines(qx_output* output, int32_t handle,
                            const uint16_t* raw, size_t raw_bytes,
                            qx_out* reply, ft_err* error_or_null) {
  qx_output_dng* d = dng_at(output, handle, error_or_null);
  const unsigned char* rb = (const unsigned char*)(const void*)raw;
  size_t row, lines, i, bytes;
  ft_err e;
  if(!d) return -1;
  row = (size_t)d->flatfield.values_per_line * 2;
  if(raw_bytes % row) return ft_fail(error_or_null, "dng: not whole lines");
  lines = raw_bytes / row;
  bytes = (size_t)d->column_count * FT_DNG_STREAM_PIXEL_BYTES;
  qx_out_clear(reply);
  for(i = 0; i < lines && d->rows_out < d->row_count; i++) {
    int32_t rows_ready =
      ft_flatfield_image_line(&d->flatfield, rb + i * row, (uint32_t)row, &e);
    long a;
    if(rows_ready < 0) return fail_because(error_or_null, &e);
    if(rows_ready == 0) continue;
    a = d->aligned_rows_out++;
    if(a < d->first_row) continue;
    if(qx_out_reserve_more(reply, bytes, NULL))
      return ft_fail(error_or_null, "out of memory");
    ft_dng_stream_read_row(
      d->flatfield.corrected_line + (size_t)d->first_column * 3, 0,
      reply->bytes + reply->length, (uint32_t)bytes);
    ft_sha256_add(&d->digest_of_bytes_out, reply->bytes + reply->length, bytes);
    d->bytes_out += bytes;
    qx_out_set_length(reply, reply->length + bytes);
    d->rows_out++;
  }
  return (int32_t)(d->row_count - d->rows_out);
}

int32_t qx_output_dng_end(qx_output* output, int32_t handle, qx_out* reply,
                          ft_err* error_or_null) {
  qx_output_dng* d = dng_at(output, handle, error_or_null);
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  int32_t status = 0;
  if(!d) return -1;
  qx_out_clear(reply);
  if(d->rows_out < d->row_count) {
    status =
      ft_fail(error_or_null, "dng: %ld of %ld rows", d->rows_out, d->row_count);
  } else {
    ft_sha256_end(&d->digest_of_bytes_out, digest);
    ft_sha256_hex(digest, hex);
    status = qx_out_append_format(
      reply, error_or_null,
      "{\"sha256\":\"%s\",\"bytes\":%llu,\"columns\":%ld,"
      "\"rows\":%ld}",
      hex, (unsigned long long)d->bytes_out, d->column_count, d->row_count);
  }
  qx_output_dng_abort(output, handle, NULL);
  return status;
}

int32_t qx_output_dng_abort(qx_output* output, int32_t handle,
                            ft_err* error_or_null) {
  qx_output_dng* d = dng_at(output, handle, error_or_null);
  if(!d) return -1;
  dng_free(d);
  output->dngs[handle - 1] = NULL;
  return 0;
}

void qx_output_render_abort(qx_output* output) {
  jpeg_free(output->render);
  output->render = NULL;
}

int32_t qx_output_render_begin(qx_output* output, int32_t frame,
                               const uint8_t* dng_head, size_t dng_head_bytes,
                               size_t dng_file_bytes, int32_t thumb_long_edge,
                               const ft_output* srgb,
                               char text_out[QX_OUTPUT_TEXT_BYTES],
                               qx_out* reply, ft_err* error_or_null) {
  ft_dng_header h;
  qx_output_jpeg* j;
  ft_err e;
  uint32_t pw, ph;
  qx_output_render_abort(output);
  if(thumb_long_edge < 0)
    return ft_fail(error_or_null, "render: a thumb's long edge is >= 0");
  if(!dng_head) return ft_fail(error_or_null, "render: no DNG header");
  if(ft_parse_dng_header(dng_head, dng_head_bytes, dng_file_bytes, &h, &e))
    return fail_because(error_or_null, &e);
  if(h.row_bytes != h.columns * FT_DNG_STREAM_PIXEL_BYTES)
    return ft_fail(error_or_null, "render: not 16-bit RGB rows");
  j = calloc(1, sizeof *j);
  if(!j) return ft_fail(error_or_null, "out of memory");
  j->srgb = srgb;
  j->reply = reply;
  j->frame = frame;
  j->row_count = (long)h.rows;
  j->column_count = (int)h.columns;
  j->has_noise_profile = h.has_noise_profile;
  memcpy(j->noise_profile, h.noise_profile_slope_offset_rgb,
         sizeof j->noise_profile);
  j->render_ppi = h.ppi;
  j->render_thumb_long_edge = thumb_long_edge;
  ft_get_print_proxy_size(h.columns, h.rows, &pw, &ph);
  j->balance_boxes = malloc(sizeof *j->balance_boxes);
  if(!j->balance_boxes ||
     qx_box_average_begin(j->balance_boxes, j->row_count, j->column_count,
                          (int32_t)pw, (int32_t)ph, NULL)) {
    jpeg_free(j);
    return ft_fail(error_or_null, "out of memory");
  }
  output->render = j;
  qx_out_clear(reply);
  snprintf(text_out, QX_OUTPUT_TEXT_BYTES,
           "rows=%u\ncolumns=%u\ndata=%llu\nrow_bytes=%u\n", (unsigned)h.rows,
           (unsigned)h.columns, (unsigned long long)h.data_offset,
           (unsigned)h.row_bytes);
  return 0;
}

int32_t qx_output_render_measure_rows(qx_output* output, const uint8_t* rows,
                                      size_t row_bytes_given, qx_out* reply,
                                      ft_err* error_or_null) {
  qx_output_jpeg* j = output->render;
  size_t row_bytes;
  if(!j) return ft_fail(error_or_null, "render: none begun");
  if(!j->balance_boxes)
    return ft_fail(error_or_null, "render: measured already");
  row_bytes = (size_t)j->column_count * FT_DNG_STREAM_PIXEL_BYTES;
  if(row_bytes_given % row_bytes || (row_bytes_given && !rows))
    return ft_fail(error_or_null, "render: not whole rows");
  qx_out_clear(reply);
  if(qx_box_average_add_dng_rows(j->balance_boxes, rows,
                                 row_bytes_given / row_bytes, NULL))
    return ft_fail(error_or_null, "out of memory");
  return (int32_t)(j->row_count - j->balance_boxes->dng_rows_in);
}

const ft_image* qx_output_render_balance_proxy(const qx_output* output) {
  if(!output->render || !output->render->balance_boxes) return NULL;
  return &output->render->balance_boxes->image;
}

int32_t qx_output_render_frame(const qx_output* output) {
  return output->render ? output->render->frame : -1;
}

int32_t qx_output_render_open(qx_output* output, const qx_frame_print* print,
                              qx_out* reply, ft_err* error_or_null) {
  qx_output_jpeg* j = output->render;
  if(!j) return ft_fail(error_or_null, "render: none begun");
  j->reply = reply;
  if(j->balance_boxes) {
    qx_box_average_free(j->balance_boxes);
    free(j->balance_boxes);
    j->balance_boxes = NULL;
  }
  return open_frame_jpeg(j, print, j->render_ppi, j->render_thumb_long_edge,
                         error_or_null);
}

int32_t qx_output_render_rows(qx_output* output, const uint8_t* rows,
                              size_t row_bytes_given, qx_out* reply,
                              ft_err* error_or_null) {
  qx_output_jpeg* j = output->render;
  size_t row_bytes, count, i, c;
  if(!j) return ft_fail(error_or_null, "render: none begun");
  if(!j->jpeg_stream)
    return ft_fail(error_or_null, "render: its rows measured first");
  row_bytes = (size_t)j->column_count * FT_DNG_STREAM_PIXEL_BYTES;
  if(row_bytes_given % row_bytes || (row_bytes_given && !rows))
    return ft_fail(error_or_null, "render: not whole rows");
  count = row_bytes_given / row_bytes;
  j->reply = reply;
  qx_out_clear(reply);
  for(i = 0; i < count && j->rows_printed < j->row_count; i++) {
    const uint8_t* row = rows + i * row_bytes;
    for(c = 0; c < (size_t)j->column_count * 3; c++)
      j->row[c] =
        (float)ft_read_little_endian16(row + 2 * c) / DNG_SAMPLE_FULL_SCALE;
    if(reduce_then_print_row(j, error_or_null)) return -1;
  }
  return (int32_t)(j->row_count - j->rows_printed);
}

int32_t qx_output_render_end(qx_output* output,
                             char text_out[QX_OUTPUT_TEXT_BYTES], qx_out* reply,
                             ft_err* error_or_null) {
  qx_output_jpeg* j = output->render;
  int32_t status;
  if(!j) return ft_fail(error_or_null, "render: none begun");
  if(!j->jpeg_stream)
    return ft_fail(error_or_null, "render: its rows measured first");
  j->reply = reply;
  status = finish_jpeg_and_thumb(j, text_out, error_or_null);
  qx_output_render_abort(output);
  return status;
}

void qx_output_digest_begin(qx_output* output) {
  ft_sha256_begin(&output->digest);
  output->digest_bytes = 0;
  output->is_digesting = true;
}

int32_t qx_output_digest_add(qx_output* output, const uint8_t* bytes,
                             size_t length, ft_err* error_or_null) {
  if(!output->is_digesting) return ft_fail(error_or_null, "sha256: none begun");
  if(length && !bytes) return ft_fail(error_or_null, "sha256: no bytes");
  ft_sha256_add(&output->digest, bytes, length);
  output->digest_bytes += length;
  return 0;
}

int32_t qx_output_digest_end(qx_output* output, qx_out* reply,
                             ft_err* error_or_null) {
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  if(!output->is_digesting) return ft_fail(error_or_null, "sha256: none begun");
  output->is_digesting = false;
  ft_sha256_end(&output->digest, digest);
  ft_sha256_hex(digest, hex);
  qx_out_clear(reply);
  return qx_out_append_format(reply, error_or_null,
                              "{\"sha256\":\"%s\",\"bytes\":%llu}", hex,
                              (unsigned long long)output->digest_bytes);
}
