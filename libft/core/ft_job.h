/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_JOB_H
#define FT_JOB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"
#include "ft_holder.h"

typedef struct ft_job_frame {
  uint32_t number;
  uint32_t source_line_or_0;
  ft_frame_type type;
  bool is_included;
  double output_ppi;
  int32_t bin_or_0_fastest;
  double along_start_mm;
  double across_start_mm;
  double along_length_mm;
  double across_width_mm;
  double tilt_degrees;
  bool has_sprockets_in_window;
  bool should_straighten;
  bool is_detection_unsure;
  bool was_scanned;
  int64_t measured_focus_offset_steps;
  int32_t scan_or_0;
  double target_long_side_pixels_or_0;
  bool has_focus_probe_before_window;
  bool prefers_speed_over_dmax;
  bool wants_hdr;
} ft_job_frame;

typedef struct ft_job {
  char holder_type[FT_HOLDER_ID_MAX];
  ft_film film;
  ft_focus_mode focus_mode;
  int64_t shifted_focus_offset_steps;
  bool has_film_base;
  double base_or_slide_black_density[3];
  double target_long_side_pixels_or_0;
  bool every_frame_at_strip_ppi;
  uint32_t next_frame_number;
  uint32_t frame_count;
  ft_job_frame frames[FT_MAX_FRAMES_PER_STRIP];
} ft_job;

#define FT_JOB_FIELD_OUT_OF_RANGE ((size_t)-1)
#define FT_TARGET_PIXELS_KEY "target_px"
#define FT_TARGET_PIXELS_KEY_OF_OLDER_FILES "share"
#define FT_EVERY_FRAME_AT_STRIP_PPI_KEY "every_frame_at_strip_ppi"
#define FT_EVERY_FRAME_AT_STRIP_PPI_KEY_OF_OLDER_FILES "hf_half_res"

size_t ft_format_job(const ft_job* job, char* text, size_t text_capacity);

int32_t ft_parse_job(ft_job* job, const char* text, size_t text_length,
                     ft_err* error);

int32_t ft_validate_job(const ft_job* job, const ft_lens* lens, ft_err* error);

int32_t ft_get_frame_bin(const ft_job_frame* frame, double scale_ceiling_ppi);

double ft_get_frame_target_long_side_pixels(const ft_job* job,
                                            const ft_job_frame* frame);

#endif
