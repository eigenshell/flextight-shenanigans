/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_STREAM_DETECT_H
#define FT_STREAM_DETECT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_job.h"

#define FT_OPEN_BEAM_MIN_TRANSMITTANCE 0.85f
#define FT_METAL_MAX_TRANSMITTANCE 0.005f

#define FT_STREAM_DETECT_PAD_MM 0.3
#define FT_STREAM_DETECT_GAP_NEAR_BASE_DENSITY 0.10
#define FT_STREAM_DETECT_RUN_ENDING_GAP_MM 0.4
#define FT_STREAM_DETECT_BASE_SAMPLES_MAX 512

typedef struct ft_stream_frame {
  uint32_t index;
  ft_frame_type type;
  bool is_from_grid;
  int64_t run_first_line;
  int64_t run_end_line_exclusive;
  double along_start_mm;
  double along_end_mm;
  double across_start_mm;
  double across_end_mm;
} ft_stream_frame;

#define FT_FRAME_LENGTHS_MAX 4

typedef struct ft_frame_length {
  ft_frame_type type;
  double nominal_mm;
  double min_between_gaps_mm;
  double max_between_gaps_mm;
} ft_frame_length;

typedef struct ft_frame_rules {
  double classify_start_mm;
  double classify_end_mm;
  double image_start_mm;
  double image_end_mm;
  uint32_t length_count;
  ft_frame_length lengths[FT_FRAME_LENGTHS_MAX];
  double grid_cut_after_mm;
  double grid_cut_at_mm;
  bool can_faint_film_continue_a_frame;
} ft_frame_rules;

typedef struct ft_stream_base {
  bool is_known;
  float density[3];
  float sample_ring[FT_STREAM_DETECT_BASE_SAMPLES_MAX][3];
  int32_t sample_count;
  int32_t sample_next;
} ft_stream_base;

typedef struct ft_stream_detector {
  ft_axes axes;
  int32_t pixels;
  ft_film film;
  const ft_holder* holder;
  ft_frame_rules rules;
  int32_t band_start_column;
  int32_t band_end_column_exclusive;
  int32_t image_search_start_column;
  int32_t image_search_end_column_exclusive;
  int32_t run_ending_gap_lines;
  int32_t short_gap_lines;
  int32_t grid_cut_after_lines;
  int32_t grid_cut_at_lines_from_run_start;
  int32_t base_samples_kept_max;

  int64_t lines_fed;
  ft_stream_base base;
  ft_stream_base base_before_the_newest;
  bool is_newest_base_on_trial;
  int64_t newest_base_line;
  bool has_thinnest_film_density;
  float thinnest_film_density[3];
  bool is_last_run_ended_by_gap;
  int64_t open_run_start_line;
  bool is_open_run_started_at_gap_or_cut;
  int64_t gap_streak_start_line;
  int32_t gap_streak_lines;
  int64_t last_short_gap_start_line;
  int64_t last_short_gap_end_line;
  uint16_t* open_run_density_histograms;
  uint16_t* open_run_film_lines_per_column;
  double* faint_density_sum_per_column;
  uint16_t* faint_film_lines_per_column;
  float* band_block_densities;
  float* recent_band_block_densities;
  bool* is_recent_line_mostly_base;

  bool is_partial_frame_held;
  bool is_held_frame_started_at_gap_or_cut;
  int64_t bare_film_end_line;
  int64_t last_run_bare_film_end_line;
  float evenest_bare_film_spread_density;
  float latest_gap_density;
  float bare_film_density;

  uint32_t frame_count;
  ft_stream_frame frames[FT_MAX_FRAMES_PER_STRIP];
  bool is_any_frame_from_grid;
} ft_stream_detector;

int32_t ft_init_stream_detector(ft_stream_detector* detector,
                                const ft_axes* preview_axes,
                                uint32_t pixels_per_line, ft_film film,
                                const ft_holder* holder,
                                const ft_frame_rules* rules, ft_err* error);

bool ft_find_frame_rules(const char* holder_id, ft_frame_rules* rules);

void ft_free_stream_detector(ft_stream_detector* detector);

uint32_t ft_detect_stream_line(ft_stream_detector* detector,
                               const float* line_transmittance_rgb);

uint32_t ft_end_stream_detection(ft_stream_detector* detector);

bool ft_get_stream_base(const ft_stream_detector* detector,
                        float base_transmittance_out[3]);

typedef struct ft_detected_frame {
  uint32_t index;
  ft_frame_type type;
  double along_start_mm;
  double along_end_mm;
  double across_start_mm;
  double across_end_mm;
  bool is_detection_unsure;
} ft_detected_frame;

typedef struct ft_layout {
  float base_transmittance[3];
  uint32_t frame_count;
  ft_detected_frame frames[FT_MAX_FRAMES_PER_STRIP];
} ft_layout;

void ft_convert_layout_to_job(const ft_layout* layout, const ft_holder* holder,
                              ft_film film, double ppi, ft_job* job);

#endif
