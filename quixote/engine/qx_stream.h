/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_STREAM_H
#define QX_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_stream_detect.h"
#include "qx_flat.h"
#include "qx_strip_view.h"

#define QX_STREAM_NOISE_PROFILE_VALUES 6

typedef enum qx_stream_state {
  QX_STREAM_NONE,
  QX_STREAM_OPEN,
  QX_STREAM_ENDED
} qx_stream_state;

typedef struct qx_stream {
  qx_stream_state state;
  int32_t pixels_per_line;
  int32_t detector_frames_taken;
  ft_axes axes;
  qx_flat flat;
  bool has_noise_profile;
  double noise_profile[QX_STREAM_NOISE_PROFILE_VALUES];
  float* last_two_flat_lines;
  int64_t raw_lines_in;
  float* rows;
  int64_t row_count;
  int64_t row_capacity;
  ft_stream_detector detector;
  bool is_detecting_frames;
  bool has_grid_frame;
} qx_stream;

typedef int32_t qx_stream_take_frame(void* taker,
                                     const ft_stream_frame* detected,
                                     const float base_transmittance[3],
                                     bool has_film_base, ft_err* error_or_null);

void qx_stream_free(qx_stream* stream);

int32_t qx_stream_begin(qx_stream* stream, int32_t ccd_centre_pixel,
                        const uint16_t* calibration, size_t calibration_bytes,
                        const char* faulty_text, size_t faulty_text_length,
                        const char* meta, size_t meta_length, ft_film film,
                        const ft_holder* holder, ft_err* error_or_null);

int32_t qx_stream_feed(qx_stream* stream, const uint16_t* raw, size_t raw_bytes,
                       qx_stream_take_frame* take_frame, void* taker,
                       ft_err* error_or_null);

int32_t qx_stream_end(qx_stream* stream, qx_stream_take_frame* take_frame,
                      void* taker, ft_err* error_or_null);

qx_strip_view qx_stream_strip_view(const qx_stream* stream);

#endif
