/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_PLAN_H
#define QX_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"

int32_t qx_plan_js_to_int32(double number);

double qx_plan_js_math_round(double number);

typedef struct qx_plan_sizes {
  double* target_long_side_px_or_0_unplanned;
  int32_t* focus_probe_before_window;
  int32_t* speed_over_dmax;
  size_t count;
  bool is_empty;
} qx_plan_sizes;

int qx_plan_sizes_read(const char* text, size_t length,
                       const int32_t* job_frame_numbers, size_t job_frame_count,
                       qx_plan_sizes* sizes, ft_err* error);
void qx_plan_sizes_free(qx_plan_sizes* sizes);

char* qx_plan_dofs(const char* job_json, size_t length, ft_err* error);

char* qx_plan_task(const char* text, size_t length, ft_err* error);

char* qx_plan_band(const double ppi_bin_window_xy_um_crop_xywh_um[8],
                   ft_err* error);

typedef struct qx_plan_sharp {
  double* offsets;
  double* scores;
  size_t count;
} qx_plan_sharp;

int qx_plan_sharp_read(const char* text, size_t length, qx_plan_sharp* sharp,
                       ft_err* error);
void qx_plan_sharp_free(qx_plan_sharp* sharp);

char* qx_plan_probe_check(double band_score, const char* found_json,
                          size_t found_length, ft_err* error);

typedef struct qx_plan_probe_asked {
  double depth_of_field_steps;
  double ppi;
  double bin;
  double centre_steps;
  const ft_lens* lens;
} qx_plan_probe_asked;

char* qx_plan_answer(const char* decide_json, size_t length,
                     const qx_plan_probe_asked* asked, const char* frames_said,
                     ft_err* error);

char* qx_plan_single_pass_answer(const char* decide_json, size_t length,
                                 const qx_plan_probe_asked* asked,
                                 const char* frames_said, ft_err* error);

char* qx_plan_probe_step(const char* text, size_t length, ft_err* error);

#define QX_PLAN_FRAME_PREFIX_BYTES 32
#define QX_PLAN_FRAME_NAME_BYTES 96

char* qx_plan_frame_names(const char* prefix, double frame);

double qx_plan_split_cut(double x, double width, double hover_cut_x,
                         double last_tap_frame, double last_tap_x,
                         double frame);

#endif
