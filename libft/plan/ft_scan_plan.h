/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SCAN_PLAN_H
#define FT_SCAN_PLAN_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_job.h"

#define FT_SCAN_DEFAULT_LONG_SIDE_PIXELS 2000.0
#define FT_SCAN_CREEP_MARGIN_ALONG_MM 2.0
#define FT_SCAN_CUT_BLEED_MM 0.5
#define FT_FULL_FRAME_LONG_MM 36.0
#define FT_SCAN_FOCUS_BRACKET_CROPS 5
#define FT_SCAN_FOCUS_RECHECK_SCALE_RATIO 1.25
#define FT_SCAN_FOCUS_CROP_SECONDS 12.0

typedef struct ft_scan_frame {
  uint32_t job_frame_number;
  ft_frame_type type;
  double along_start_mm;
  double length_mm;
  double across_start_mm;
  double width_mm;
} ft_scan_frame;

typedef struct ft_scan_options {
  double target_long_side_pixels;
  bool every_frame_at_strip_ppi;
  double window_end_margin_mm;
  double holder_scan_length_mm;
  const ft_holder* holder;
} ft_scan_options;

typedef struct ft_scan_window {
  double along_start_mm;
  double along_length_mm;
  uint32_t first_selected_frame;
  uint32_t last_selected_frame;
} ft_scan_window;

typedef struct ft_scan_estimate {
  double ppi;
  int32_t bin;
  double optical_scale_ppi;
  double total_seconds;
  double scan_seconds;
  double focus_seconds;
  double relative_light;
  uint32_t window_count;
  ft_scan_window windows[FT_MAX_FRAMES_PER_STRIP];
} ft_scan_estimate;

void ft_init_scan_options(ft_scan_options* options, const ft_holder* holder);

double ft_get_frame_long_side_mm(const ft_scan_frame* frame,
                                 bool every_frame_at_strip_ppi);

double ft_get_scan_ppi_needed(const ft_scan_frame* frames, uint32_t frame_count,
                              const ft_scan_options* options);

int32_t ft_estimate_scan(const ft_scan_frame* selected_frames_ascending,
                         uint32_t frame_count, const ft_scan_options* options,
                         double ppi, int32_t bin, const ft_lens* lens,
                         ft_scan_estimate* estimate, ft_err* error);

int32_t ft_find_scan_candidates(const ft_scan_frame* frames,
                                uint32_t frame_count,
                                const ft_scan_options* options,
                                const ft_lens* lens,
                                ft_scan_estimate candidates[6], ft_err* error);

uint32_t ft_pick_most_light(const ft_scan_estimate* candidates,
                            uint32_t candidate_count);

uint32_t ft_pick_fastest(const ft_scan_estimate* candidates,
                         uint32_t candidate_count);

#define FT_4MP_LONG_SIDE_PIXELS 2450.0
#define FT_6MP_LONG_SIDE_PIXELS 3000.0

int32_t ft_plan_scans(ft_job* job,
                      const double* target_pixels_per_job_frame_or_0,
                      bool every_frame_at_strip_ppi, const ft_lens* lens,
                      const ft_holder* holder, ft_err* error);

int32_t ft_get_scan_window(const ft_job* job, int32_t scan,
                           const ft_scan_options* options, double* start_mm,
                           double* length_mm);

#endif
