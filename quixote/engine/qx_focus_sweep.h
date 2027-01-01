/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_FOCUS_SWEEP_H
#define QX_FOCUS_SWEEP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"
#include "ft_focus_sweep.h"
#include "ft_holder.h"
#include "qx_out.h"
#include "qx_stream.h"

typedef struct qx_focus_sweep {
  ft_lens lens;
  const ft_holder* holder;
  qx_stream preview;
  bool has_place;
  double frame_across_start_mm;
  double frame_across_end_mm;
  double band_middle_along_mm;
  uint32_t scale_index;
  ft_focus_sweep sweep;
  double peaks_steps[FT_FOCUS_SWEEP_SCALE_COUNT];
} qx_focus_sweep;

int32_t qx_focus_sweep_begin(qx_focus_sweep* focus, const char* focus_txt,
                             size_t focus_txt_length,
                             const char* connected_scanner_id_or_empty,
                             ft_err* error_or_null);

int32_t qx_focus_sweep_begin_preview(
  qx_focus_sweep* focus, int32_t ccd_centre_pixel, const uint16_t* calibration,
  size_t calibration_bytes, const char* faulty_text, size_t faulty_text_length,
  const char* meta, size_t meta_length, ft_film film, ft_err* error_or_null);

int32_t qx_focus_sweep_feed_preview(qx_focus_sweep* focus, const uint16_t* raw,
                                    size_t raw_bytes, ft_err* error_or_null);

int32_t qx_focus_sweep_end_preview(qx_focus_sweep* focus,
                                   ft_err* error_or_null);

int32_t qx_focus_sweep_add_crop(qx_focus_sweep* focus, double offset_steps,
                                double sharpness, ft_err* error_or_null);

int32_t qx_focus_sweep_next(qx_focus_sweep* focus, qx_out* reply,
                            ft_err* error_or_null);

void qx_focus_sweep_free(qx_focus_sweep* focus);

#endif
