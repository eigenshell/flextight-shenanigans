/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_FILM_SHIFT_H
#define QX_FILM_SHIFT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "qx_focus.h"
#include "qx_strip_view.h"

#define QX_FILM_SHIFT_MATCH_MIN 0.6
#define QX_FILM_SHIFT_LEAD_MIN 0.1
#define QX_FILM_SHIFT_CHANGE_MAX_MM 1.0

typedef struct qx_film_shift_question {
  const qx_strip_view* strip;
  const ft_holder* holder;
  const ft_job_frame* frame;
  const qx_focus_raw_scan* first_lines;
  int32_t scan_lines_per_line_given;
  double last_shift_mm;
  int32_t ccd_centre_pixel;
} qx_film_shift_question;

typedef struct qx_film_shift {
  double match;
  double next_best_match;
  bool is_measured;
  double shift_mm;
} qx_film_shift;

int32_t qx_film_shift_measure(const qx_film_shift_question* question,
                              qx_film_shift* found, ft_err* error_or_null);

void qx_film_shift_move_frames(ft_job* job, const ft_holder* holder,
                               double shift_mm);

double qx_film_shift_of_a_scan(const ft_job* planned, const ft_holder* holder,
                               const int* frame_numbers, int32_t frame_count,
                               const char* scan_header, size_t header_length);

#endif
