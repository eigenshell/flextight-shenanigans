/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_OUTPUT_H
#define QX_OUTPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_dng_stream.h"
#include "ft_frame_print.h"
#include "ft_image.h"
#include "ft_output.h"
#include "ft_sha256.h"
#include "qx_frame_print.h"
#include "qx_out.h"

#define QX_OUTPUT_TEXT_BYTES FT_FRAME_PRINT_TEXT_BYTES
#define QX_OUTPUT_WHOLE_WINDOW_FRAME 0
#define QX_OUTPUT_THUMB_LONG_SIDE_PX 512
#define QX_OUTPUT_DNG_HEAD_BYTES 262144
#define QX_OUTPUT_DNG_DATE_TIME_BYTES sizeof "YYYY:MM:DD HH:MM:SS"

typedef struct qx_output_jpeg qx_output_jpeg;
typedef struct qx_output_dng qx_output_dng;

typedef struct qx_output {
  qx_output_jpeg* jpegs[FT_MAX_FRAMES_PER_STRIP];
  qx_output_dng* dngs[FT_MAX_FRAMES_PER_STRIP];
  qx_output_jpeg* render;
  ft_sha256_state digest;
  uint64_t digest_bytes;
  bool is_digesting;
} qx_output;

typedef struct qx_output_window {
  const uint16_t* calibration;
  size_t calibration_bytes;
  const char* faulty_text_or_null;
  size_t faulty_text_length;
  const char* meta;
  size_t meta_length;
} qx_output_window;

void qx_output_free(qx_output* output);

int32_t qx_output_copy_dng_description_and_date(
  const char* description, size_t description_length, const char* date_time,
  size_t date_time_length, char text[FT_DNG_STREAM_DESCRIPTION_MAX],
  char stamp[QX_OUTPUT_DNG_DATE_TIME_BYTES], ft_err* error_or_null);

uint32_t qx_output_exif_orientation_after_turn(uint16_t stored_orientation,
                                               int32_t clockwise_degrees);

int32_t qx_output_jpeg_begin(qx_output* output, int32_t frame,
                             const qx_output_window* window,
                             const char* defects_or_null, size_t defects_length,
                             const qx_frame_print* print, const ft_output* srgb,
                             int32_t thumb_long_edge, qx_out* reply,
                             ft_err* error_or_null);

int32_t qx_output_jpeg_lines(qx_output* output, int32_t handle,
                             const uint16_t* raw, size_t raw_bytes,
                             qx_out* reply, ft_err* error_or_null);

int32_t qx_output_jpeg_end(qx_output* output, int32_t handle,
                           char text_out[QX_OUTPUT_TEXT_BYTES], qx_out* reply,
                           ft_err* error_or_null);

int32_t qx_output_jpeg_abort(qx_output* output, int32_t handle,
                             ft_err* error_or_null);

int32_t qx_output_dng_begin(qx_output* output, int32_t frame,
                            const qx_output_window* window,
                            const char* description, size_t description_length,
                            const char* date_time, size_t date_time_length,
                            int32_t clockwise_degrees,
                            char text_out[QX_OUTPUT_TEXT_BYTES], qx_out* reply,
                            ft_err* error_or_null);

int32_t qx_output_dng_lines(qx_output* output, int32_t handle,
                            const uint16_t* raw, size_t raw_bytes,
                            qx_out* reply, ft_err* error_or_null);

int32_t qx_output_dng_end(qx_output* output, int32_t handle, qx_out* reply,
                          ft_err* error_or_null);

int32_t qx_output_dng_abort(qx_output* output, int32_t handle,
                            ft_err* error_or_null);

int32_t qx_output_render_begin(qx_output* output, int32_t frame,
                               const uint8_t* dng_head, size_t dng_head_bytes,
                               size_t dng_file_bytes, int32_t thumb_long_edge,
                               const ft_output* srgb,
                               char text_out[QX_OUTPUT_TEXT_BYTES],
                               qx_out* reply, ft_err* error_or_null);

int32_t qx_output_render_measure_rows(qx_output* output, const uint8_t* rows,
                                      size_t row_bytes_given, qx_out* reply,
                                      ft_err* error_or_null);

const ft_image* qx_output_render_balance_proxy(const qx_output* output);

int32_t qx_output_render_frame(const qx_output* output);

int32_t qx_output_render_open(qx_output* output, const qx_frame_print* print,
                              qx_out* reply, ft_err* error_or_null);

int32_t qx_output_render_rows(qx_output* output, const uint8_t* rows,
                              size_t row_bytes_given, qx_out* reply,
                              ft_err* error_or_null);

int32_t qx_output_render_end(qx_output* output,
                             char text_out[QX_OUTPUT_TEXT_BYTES], qx_out* reply,
                             ft_err* error_or_null);

void qx_output_render_abort(qx_output* output);

void qx_output_digest_begin(qx_output* output);

int32_t qx_output_digest_add(qx_output* output, const uint8_t* bytes,
                             size_t length, ft_err* error_or_null);

int32_t qx_output_digest_end(qx_output* output, qx_out* reply,
                             ft_err* error_or_null);

#endif
