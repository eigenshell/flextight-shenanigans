/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SHARE_H
#define FT_SHARE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"
#include "ft_job.h"

#define FT_SHARE_DEFAULT_LONG_SIDE_PIXELS 2000.0
#define FT_SHARE_CREEP_MARGIN_ALONG_MM 2.0
#define FT_SHARE_CUT_BLEED_MM 0.5
#define FT_SHARE_FULL_FRAME_LONG_MM 36.0
#define FT_SHARE_FOCUS_BRACKET_CROPS 5
#define FT_SHARE_FOCUS_RECHECK_SCALE_RATIO 1.25
#define FT_SHARE_FOCUS_CROP_SECONDS 12.0

typedef struct ft_share_frame {
  uint32_t job_frame_number;
  ft_frame_type type;
  double along_start_mm;
  double length_mm;
  double across_start_mm;
  double width_mm;
} ft_share_frame;

typedef struct ft_share_options {
  double target_long_side_pixels;
  bool every_frame_at_strip_ppi;
  double window_end_margin_mm;
  double holder_scan_length_mm;
} ft_share_options;

typedef struct ft_share_window {
  double along_start_mm;
  double along_length_mm;
  uint32_t first_selected_frame;
  uint32_t last_selected_frame;
} ft_share_window;

typedef struct ft_share_estimate {
  double ppi;
  int32_t bin;
  double optical_scale_ppi;
  double total_seconds;
  double scan_seconds;
  double focus_seconds;
  double relative_light;
  uint32_t window_count;
  ft_share_window windows[FT_MAX_FRAMES_PER_STRIP];
} ft_share_estimate;

void ft_init_share_options(ft_share_options* options,
                           double holder_scan_length_mm);

double ft_get_share_long_side_mm(const ft_share_frame* frame,
                                 bool every_frame_at_strip_ppi);

double ft_get_share_ppi_needed(const ft_share_frame* frames,
                               uint32_t frame_count,
                               const ft_share_options* options);

int32_t ft_estimate_share(const ft_share_frame* selected_frames_ascending,
                          uint32_t frame_count, const ft_share_options* options,
                          double ppi, int32_t bin, const ft_lens* lens,
                          ft_share_estimate* estimate, ft_err* error);

int32_t ft_find_share_candidates(const ft_share_frame* frames,
                                 uint32_t frame_count,
                                 const ft_share_options* options,
                                 const ft_lens* lens,
                                 ft_share_estimate candidates[6],
                                 ft_err* error);

uint32_t ft_pick_most_light(const ft_share_estimate* candidates,
                            uint32_t candidate_count);

uint32_t ft_pick_fastest(const ft_share_estimate* candidates,
                         uint32_t candidate_count);

#define FT_SHARE_4MP_PIXELS 2450.0
#define FT_SHARE_6MP_PIXELS 3000.0

int32_t ft_plan_share_sizes(ft_job* job,
                            const double* target_pixels_per_job_frame_or_0,
                            bool every_frame_at_strip_ppi, const ft_lens* lens,
                            double scan_length_mm, ft_err* error);

int32_t ft_get_share_group_window(const ft_job* job, int32_t group,
                                  const ft_share_options* options,
                                  double* start_mm, double* length_mm);

#endif
