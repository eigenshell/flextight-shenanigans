/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_FOCUS_H
#define QX_FOCUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_edgeband.h"
#include "ft_focus.h"
#include "ft_focus_probe.h"
#include "ft_focusmap.h"
#include "ft_geom.h"
#include "ft_job.h"
#include "ft_scan_request.h"
#include "qx_flat.h"
#include "qx_out.h"
#include "qx_strip_view.h"

#define QX_FOCUS_PROBE_CROPS_MAX 16

typedef struct qx_focus_strip_frame {
  int32_t frame_number;
  double band_middle_along_mm;
  int32_t scale_bucket;
  int64_t focus_offset_steps;
  double in_focus_score;
} qx_focus_strip_frame;

typedef struct qx_focus {
  int64_t probe_offsets_ascending_steps[QX_FOCUS_PROBE_CROPS_MAX];
  double probe_sharpness[QX_FOCUS_PROBE_CROPS_MAX];
  int32_t probe_crop_count;
  ft_focusmap map;
  char holder[FT_FOCUSMAP_HOLDER_MAX];
  qx_focus_strip_frame strip_frames[FT_MAX_FRAMES_PER_STRIP];
  int32_t strip_frame_count;
  bool is_single_pass;
  double film_shift_mm;
  ft_edge_scan edge_scan;
  bool is_edge_scanning;
  char edge_holder[FT_FOCUSMAP_HOLDER_MAX];
  int32_t edge_bucket;
  qx_flat edge_flat;
  uint32_t edge_blocks_told;
  ft_axes edge_preview_axes;
  bool has_edge_preview_axes;
} qx_focus;

typedef struct qx_focus_raw_scan {
  const uint16_t* raw;
  size_t raw_bytes;
  const uint16_t* calibration;
  size_t calibration_bytes;
  const char* faulty_text;
  size_t faulty_text_length;
  const char* meta;
  size_t meta_length;
} qx_focus_raw_scan;

typedef struct qx_focus_probe_question {
  double ppi;
  int32_t bin;
  double centre_steps;
  double width;
  double reference;
  int32_t lean;
} qx_focus_probe_question;

typedef struct qx_focus_probe_verdict {
  ft_probe_outcome outcome;
  int64_t next_crop_offset_steps;
  double peak_steps;
  double top;
  double width_per_model;
  double curve_k;
  int32_t crop_count;
  ft_probe_why why_no_focus;
  int64_t crop_spacing_steps;
} qx_focus_probe_verdict;

typedef struct qx_focus_calibration_verdict {
  int32_t bucket;
  uint32_t result_count;
  int64_t median_steps;
  double dof95_steps;
  bool needs_calibration;
} qx_focus_calibration_verdict;

typedef struct qx_focus_window_question {
  const ft_job* plan;
  int32_t scan;
  const ft_crop_request* request;
  int64_t step;
  int32_t bucket;
  double scale;
} qx_focus_window_question;

typedef struct qx_focus_window_verdict {
  bool has_band;
  double crop_mm[4];
  int32_t frame;
  double band_mm;
  int64_t base_steps;
  ft_focusmap_base_source base_source;
  int64_t offset_steps;
  int32_t lean;
  const qx_focus_strip_frame* offset_from_or_null;
  const qx_focus_strip_frame* lean_from_or_null;
  double dof95_steps;
  bool is_map_trusted;
} qx_focus_window_verdict;

typedef struct qx_focus_probe_start {
  double width;
  double reference;
  int32_t crop_count;
  int64_t crop_offsets_steps[FT_PROBE_SINGLE_PASS_FIRST_CROPS];
} qx_focus_probe_start;

typedef struct qx_focus_scan_verdict {
  double scale;
  int64_t step;
  int32_t bucket;
  qx_focus_window_verdict window;
  qx_focus_probe_start probe;
  bool is_probe;
  bool is_skipped;
} qx_focus_scan_verdict;

typedef struct qx_focus_peak_result {
  int32_t bucket;
  double offset_steps;
  int32_t crop_count;
  double miss_steps;
  double width_per_model;
  double top;
  int32_t date_yyyymmdd;
} qx_focus_peak_result;

typedef struct qx_focus_edge_window {
  int32_t bucket;
  const uint16_t* calibration;
  size_t calibration_bytes;
  int64_t pixels_per_line;
  int64_t ppi;
  double along_mm;
  const ft_axes* preview_axes_or_null;
} qx_focus_edge_window;

void qx_focus_free(qx_focus* focus);

void qx_focus_probe_reset(qx_focus* focus);

int32_t qx_focus_probe_add_crop(qx_focus* focus, double offset_steps,
                                double sharpness, ft_err* error_or_null);

int32_t qx_focus_measure_region_sharpness(const qx_focus_raw_scan* scan,
                                          int64_t first_column,
                                          int64_t column_count,
                                          double* sharpness_out,
                                          ft_err* error_or_null);

int32_t qx_focus_measure_whole_width_sharpness(const qx_focus_raw_scan* scan,
                                               double* sharpness_out,
                                               ft_err* error_or_null);

int32_t qx_focus_reply_sharpness(qx_out* reply, double sharpness,
                                 ft_err* error_or_null);

int32_t qx_focus_judge_probe(const qx_focus* focus, const ft_lens* lens,
                             const qx_focus_probe_question* question,
                             qx_focus_probe_verdict* verdict_out,
                             ft_err* error_or_null);

int32_t qx_focus_reply_probe_verdict(qx_out* reply,
                                     const qx_focus_probe_verdict* verdict,
                                     ft_err* error_or_null);

int32_t qx_focus_judge_calibration(const qx_focus* focus, const ft_lens* lens,
                                   double ppi, int32_t bin,
                                   qx_focus_calibration_verdict* verdict_out,
                                   ft_err* error_or_null);

int32_t qx_focus_reply_calibration_verdict(
  qx_out* reply, const qx_focus_calibration_verdict* verdict,
  ft_err* error_or_null);

qx_focus_window_verdict qx_focus_judge_window(
  const qx_focus* focus, const ft_lens* lens, const qx_strip_view* strip,
  const qx_focus_window_question* question);

qx_focus_probe_start qx_focus_plan_probe(
  const qx_focus* focus, const qx_focus_window_question* question,
  const qx_focus_window_verdict* verdict);

qx_focus_scan_verdict qx_focus_judge_scan(const qx_focus* focus,
                                          const ft_lens* lens,
                                          const qx_strip_view* strip,
                                          const ft_job* plan, int32_t scan,
                                          const ft_crop_request* request,
                                          int64_t window_ppi);

double qx_focus_band_height_mm(double ppi, int32_t bin);

int32_t qx_focus_strip_load(qx_focus* focus, const char* text, size_t length);

int32_t qx_focus_strip_put(qx_focus* focus, int32_t frame_number,
                           double band_mm, int32_t bucket, double offset_steps,
                           double top, qx_out* reply, ft_err* error_or_null);

int32_t qx_focus_put_film_shift(qx_focus* focus, double shift_mm, qx_out* reply,
                                ft_err* error_or_null);

int32_t qx_focus_map_load(qx_focus* focus, const char* text, size_t length,
                          ft_err* error_or_null);

int32_t qx_focus_reply_unknown_holders(const qx_focus* focus, qx_out* reply,
                                       ft_err* error_or_null);

int32_t qx_focus_use_holder(qx_focus* focus, const char* holder,
                            ft_err* error_or_null);

bool qx_focus_has_holder(const qx_focus* focus);

int32_t qx_focus_record_peak(qx_focus* focus, const qx_focus_peak_result* peak,
                             qx_out* reply, ft_err* error_or_null);

int32_t qx_focus_edge_begin(qx_focus* focus, const qx_focus_edge_window* window,
                            ft_err* error_or_null);

int32_t qx_focus_edge_add_lines(qx_focus* focus, const uint16_t* raw,
                                size_t raw_bytes, qx_out* reply,
                                ft_err* error_or_null);

int32_t qx_focus_edge_end(qx_focus* focus, qx_out* reply,
                          ft_err* error_or_null);

int32_t qx_focus_edge_join(qx_focus* focus, bool is_new_strip, qx_out* reply,
                           ft_err* error_or_null);

#endif
