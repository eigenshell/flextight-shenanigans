/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_FRAMES_H
#define QX_FRAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_job.h"
#include "ft_stream_detect.h"
#include "qx_out.h"

#define QX_FRAMES_PLANNER_DEFAULT_PPI 2000
#define QX_FRAMES_LABEL_BYTES 16

typedef struct qx_frames_label {
  int32_t frame;
  char text[QX_FRAMES_LABEL_BYTES];
} qx_frames_label;

typedef struct qx_frames {
  ft_job base;
  bool has_base;
  ft_job plan;
  bool has_plan;
  uint32_t film_base_generation;
  uint32_t first_frame_number;
  qx_frames_label labels[FT_MAX_FRAMES_PER_STRIP];
  int32_t label_count;
} qx_frames;

typedef struct qx_frames_edit {
  int32_t numbers[FT_MAX_FRAMES_PER_STRIP];
  int32_t number_count;
  int32_t recut[FT_MAX_FRAMES_PER_STRIP];
  int32_t recut_count;
  int32_t dropped[FT_MAX_FRAMES_PER_STRIP];
  int32_t dropped_count;
  bool drops_every_preview_not_in_the_job;
  bool reports_shift;
  bool has_shift;
  double shift_along_mm;
  double shift_across_mm;
} qx_frames_edit;

int32_t qx_frames_load(qx_frames* frames, const char* text, size_t length,
                       ft_err* error_or_null);

int32_t qx_frames_take_labels(qx_frames* frames, const char* labels_by_n_json,
                              size_t length, ft_err* error_or_null);

int32_t qx_frames_load_plan(qx_frames* frames, const char* text, size_t length,
                            ft_err* error_or_null);

void qx_frames_begin_strip(qx_frames* frames, const char* holder_type_id,
                           ft_film film, uint32_t first_frame_number);

int32_t qx_frames_add_detected(qx_frames* frames,
                               const ft_stream_frame* detected,
                               const float base_transmittance[3],
                               bool has_film_base, ft_job_frame* added,
                               ft_err* error_or_null);

int32_t qx_frames_take_windows(qx_frames* frames, const ft_lens* lens,
                               const char* text, size_t length,
                               qx_frames_edit* edit, ft_err* error_or_null);

int32_t qx_frames_move_box(qx_frames* frames, const ft_lens* lens,
                           int32_t frame, const double* box,
                           const char* preview_meta, size_t meta_length,
                           qx_frames_edit* edit, ft_err* error_or_null);

int32_t qx_frames_set(qx_frames* frames, const ft_lens* lens, const char* text,
                      size_t length, qx_frames_edit* edit,
                      ft_err* error_or_null);

int32_t qx_frames_add(qx_frames* frames, const ft_lens* lens, const double* box,
                      const char* preview_meta, size_t meta_length,
                      qx_frames_edit* edit, ft_err* error_or_null);

int32_t qx_frames_split(qx_frames* frames, const ft_lens* lens, int32_t frame,
                        double at, const char* preview_meta, size_t meta_length,
                        qx_frames_edit* edit, ft_err* error_or_null);

int32_t qx_frames_merge(qx_frames* frames, const ft_lens* lens, int32_t frame,
                        qx_frames_edit* edit, ft_err* error_or_null);

int32_t qx_frames_redetect(qx_frames* frames, const ft_lens* lens,
                           const char* old_text, size_t length,
                           qx_frames_edit* edit, ft_err* error_or_null);

int32_t qx_frames_plan(qx_frames* frames, const ft_lens* lens,
                       const double* target_pixels, const int* probe,
                       const int32_t* speed_over_dmax_or_null, int32_t count,
                       ft_err* error_or_null);

void qx_frames_forget_plan(qx_frames* frames);

const ft_job* qx_frames_base_or_null(const qx_frames* frames);

const ft_job* qx_frames_plan_or_null(const qx_frames* frames);

const ft_job* qx_frames_plan_else_base_or_null(const qx_frames* frames);

int32_t qx_frames_find_slot_or_minus1(const ft_job* job, int32_t frame);

void qx_frames_preview_axes_else_on(const char* preview_meta,
                                    size_t meta_length,
                                    int32_t ccd_centre_pixel,
                                    const ft_holder* strip_holder_or_null,
                                    ft_axes* axes);

int32_t qx_frames_edit_json(const qx_frames* frames, const qx_frames_edit* edit,
                            qx_out* reply, ft_err* error_or_null);

int32_t qx_frames_job_text(const ft_job* job, qx_out* reply,
                           ft_err* error_or_null);

int32_t qx_frames_frame_json(const ft_job_frame* frame,
                             const ft_job* plan_or_null,
                             const ft_axes* preview_axes, const ft_lens* lens,
                             bool is_first, qx_out* reply,
                             ft_err* error_or_null);

int32_t qx_frames_job_json(const qx_frames* frames, const ft_lens* lens,
                           const char* preview_meta, size_t meta_length,
                           qx_out* reply, ft_err* error_or_null);

#endif
