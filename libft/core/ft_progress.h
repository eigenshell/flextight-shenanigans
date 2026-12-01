/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PROGRESS_H
#define FT_PROGRESS_H

#include <stddef.h>
#include <stdint.h>

typedef enum ft_progress_type {
  FT_PROGRESS_BEGIN,
  FT_PROGRESS_UNIT,
  FT_PROGRESS_LINES,
  FT_PROGRESS_FILE,
  FT_PROGRESS_END,
  FT_PROGRESS_FOCUS,
  FT_PROGRESS_SHARP,
  FT_PROGRESS_FOCUSED,
  FT_PROGRESS_CALIBRATION
} ft_progress_type;

typedef enum ft_progress_kind {
  FT_PROGRESS_PREVIEW,
  FT_PROGRESS_WINDOW,
  FT_PROGRESS_FRAME,
  FT_PROGRESS_PASS,
  FT_PROGRESS_UPLOAD
} ft_progress_kind;

typedef enum ft_progress_status {
  FT_PROGRESS_OK,
  FT_PROGRESS_STOPPED,
  FT_PROGRESS_FAILED,
  FT_PROGRESS_REFUSED
} ft_progress_status;

typedef enum ft_progress_focus_source {
  FT_PROGRESS_FOCUS_MEASURED_BY_BRACKET,
  FT_PROGRESS_FOCUS_CHECKED_AT_HIGHER_MAGNIFICATION,
  FT_PROGRESS_FOCUS_CARRIED_FROM_EARLIER_UNIT,
  FT_PROGRESS_FOCUS_NO_PEAK
} ft_progress_focus_source;

typedef struct ft_progress {
  ft_progress_type type;
  ft_progress_kind kind;
  int32_t number;
  int32_t label;
  int64_t step;
  int64_t total;
  int64_t focus_offset_steps;
  double sharpness;
  ft_progress_focus_source focus_source;
  ft_progress_status status;
  char path[260];
} ft_progress;

#define FT_PROGRESS_BAD ((size_t)-1)

size_t ft_format_progress(const ft_progress* progress, char* line_out,
                          size_t line_capacity);

#endif
