/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_stream_detect.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_stats.h"

#define NO_FILM_MIN_OPEN_SHARE 0.50
#define METAL_MIN_DARK_SHARE 0.80
#define FLAT_LINE_MAX_PERCENTILE_SPREAD_DENSITY 0.12
#define SLIDE_GAP_MIN_DENSITY 2.0
#define BASE_SAMPLES_SPAN_MM 10.0
#define SLIVER_LENGTH_MM 3.0
#define FILM_END_LENGTH_TOLERANCE_MM 1.5
#define EXPOSED_COLUMN_MIN_LINE_SHARE 0.30
#define GROW_MAX_UNEXPOSED_MM 0.4
#define HISTOGRAM_BINS 80
#define HISTOGRAM_BIN_DENSITY 0.05
#define BLOCK_PIXELS 4
#define BASE_SAMPLES_MIN 8
#define DENSEST_TRANSMITTANCE 1e-4
#define JOB_MAX_FILM_BASE_DENSITY 4.5
#define NO_LINE -1
#define LINES_FILM_MUST_GO_ON_AFTER_A_NEW_BASE 3
#define UNCLEAR_GAP_MIN_BASE_SHARE 0.85
#define UNCLEAR_GAP_MIN_LINES 3
#define UNEXPOSED_FILM_MAX_BLOCK_SPREAD_DENSITY 0.04
#define FAINT_COLUMN_MIN_DENSITY_OVER_BARE_FILM 0.02
#define BARE_FILM_MAX_TIMES_THE_EVENEST_SPREAD 2

typedef enum line_kind { LINE_NO_FILM, LINE_GAP, LINE_FRAME } line_kind;

static double get_density_floored(double transmittance) {
  if(!(transmittance > DENSEST_TRANSMITTANCE)) {
    transmittance = DENSEST_TRANSMITTANCE;
  }
  return -log10(transmittance);
}

static bool is_open(const float* pixel) {
  return pixel[0] > FT_OPEN_BEAM_MIN_TRANSMITTANCE &&
         pixel[1] > FT_OPEN_BEAM_MIN_TRANSMITTANCE &&
         pixel[2] > FT_OPEN_BEAM_MIN_TRANSMITTANCE;
}

static bool is_dark(const float* pixel) {
  return pixel[0] < FT_METAL_MAX_TRANSMITTANCE &&
         pixel[1] < FT_METAL_MAX_TRANSMITTANCE &&
         pixel[2] < FT_METAL_MAX_TRANSMITTANCE;
}

static int32_t get_column_at_across_mm(double mm, const ft_axes* axes,
                                       bool round_up) {
  double column = (mm - axes->pixel_0_centre_across_mm) / axes->mm_per_pixel;
  if(round_up) return (int32_t)ceil(column - 1e-9);
  return (int32_t)floor(column + 1e-9);
}

static void widen_image_search_to_cover_the_band(ft_stream_detector* d) {
  if(d->image_search_start_column > d->band_start_column) {
    d->image_search_start_column = d->band_start_column;
  }
  if(d->image_search_end_column_exclusive < d->band_end_column_exclusive) {
    d->image_search_end_column_exclusive = d->band_end_column_exclusive;
  }
}

typedef struct holder_frame_rules {
  const char* holder_id;
  ft_frame_rules rules;
} holder_frame_rules;

static const holder_frame_rules HOLDER_FRAME_RULES[] = {
  {"24x217",
   {.classify_start_mm = 5.5,
    .classify_end_mm = 25.5,
    .image_start_mm = 1.5,
    .image_end_mm = 29.5,
    .length_count = 2,
    .lengths = {{FT_FRAME_FULL, 36.0, 33.0, 39.5},
                {FT_FRAME_HALF, 18.0, 15.5, 21.0}},
    .grid_cut_after_mm = 39.5,
    .grid_cut_at_mm = 36.0,
    .can_faint_film_continue_a_frame = true}},
  {"3x6x6",
   {.classify_start_mm = 5.0,
    .classify_end_mm = 53.0,
    .image_start_mm = 1.2,
    .image_end_mm = 57.3,
    .length_count = 4,
    .lengths = {{FT_FRAME_FULL, 41.5, 39.5, 44.0},
                {FT_FRAME_FULL, 56.0, 53.0, 58.5},
                {FT_FRAME_FULL, 69.5, 66.5, 72.5},
                {FT_FRAME_FULL, 84.0, 81.0, 87.0}},
    .grid_cut_after_mm = 87.0,
    .grid_cut_at_mm = 56.0}},
};

bool ft_find_frame_rules(const char* holder_id, ft_frame_rules* rules) {
  if(holder_id == NULL) return false;
  size_t count = sizeof HOLDER_FRAME_RULES / sizeof HOLDER_FRAME_RULES[0];
  for(size_t index = 0; index < count; index++) {
    if(strcmp(holder_id, HOLDER_FRAME_RULES[index].holder_id) == 0) {
      *rules = HOLDER_FRAME_RULES[index].rules;
      return true;
    }
  }
  return false;
}

static int64_t get_recent_line_slot(const ft_stream_detector* d,
                                    int64_t line_number) {
  return line_number % (d->grid_cut_after_lines + 1);
}

static int32_t get_band_block_count(const ft_stream_detector* d) {
  return (d->band_end_column_exclusive - d->band_start_column) / BLOCK_PIXELS;
}

int32_t ft_init_stream_detector(ft_stream_detector* detector,
                                const ft_axes* preview_axes,
                                uint32_t pixels_per_line, ft_film film,
                                const ft_holder* holder,
                                const ft_frame_rules* rules, ft_err* error) {
  ft_stream_detector* d = detector;
  const ft_axes* axes = preview_axes;
  uint32_t pixels = pixels_per_line;
  memset(d, 0, sizeof *d);
  double mm_per_line = axes != NULL ? axes->mm_per_line : 0;
  if(holder == NULL ||
     rules == NULL ||
     axes == NULL ||
     pixels < 1 ||
     pixels > INT32_MAX ||
     !(mm_per_line > 0) ||
     !(axes->mm_per_pixel > 0)) {
    return ft_fail(error, "stream detect: bad geometry");
  }
  d->axes = *axes;
  d->pixels = (int32_t)pixels;
  d->film = film;
  d->holder = holder;
  d->rules = *rules;
  d->band_start_column =
    get_column_at_across_mm(rules->classify_start_mm, axes, true);
  d->band_end_column_exclusive =
    get_column_at_across_mm(rules->classify_end_mm, axes, false);
  d->image_search_start_column =
    get_column_at_across_mm(rules->image_start_mm, axes, false);
  d->image_search_end_column_exclusive =
    get_column_at_across_mm(rules->image_end_mm, axes, true);
  if(d->band_start_column < 0) d->band_start_column = 0;
  if(d->band_end_column_exclusive > d->pixels) {
    d->band_end_column_exclusive = d->pixels;
  }
  if(d->image_search_start_column < 0) d->image_search_start_column = 0;
  if(d->image_search_end_column_exclusive > d->pixels) {
    d->image_search_end_column_exclusive = d->pixels;
  }
  if(d->band_end_column_exclusive - d->band_start_column < 8 * BLOCK_PIXELS) {
    return ft_fail(error,
                   "stream detect: the holder's image band is not on the "
                   "line");
  }
  widen_image_search_to_cover_the_band(d);
  d->run_ending_gap_lines =
    (int32_t)ceil(FT_STREAM_DETECT_RUN_ENDING_GAP_MM / mm_per_line - 1e-9);
  d->short_gap_lines =
    d->run_ending_gap_lines / 2 < 3 ? 3 : d->run_ending_gap_lines / 2;
  d->grid_cut_after_lines =
    (int32_t)floor(rules->grid_cut_after_mm / mm_per_line + 1e-9);
  d->grid_cut_at_lines_from_run_start =
    (int32_t)floor(rules->grid_cut_at_mm / mm_per_line + 0.5);
  d->base_samples_kept_max =
    (int32_t)floor(BASE_SAMPLES_SPAN_MM / mm_per_line + 0.5);
  if(d->base_samples_kept_max < BASE_SAMPLES_MIN) {
    d->base_samples_kept_max = BASE_SAMPLES_MIN;
  }
  if(d->base_samples_kept_max > FT_STREAM_DETECT_BASE_SAMPLES_MAX) {
    d->base_samples_kept_max = FT_STREAM_DETECT_BASE_SAMPLES_MAX;
  }
  d->open_run_start_line = NO_LINE;
  d->last_short_gap_start_line = NO_LINE;
  d->last_short_gap_end_line = NO_LINE;
  d->bare_film_end_line = NO_LINE;
  d->open_run_density_histograms =
    calloc((size_t)pixels * 3 * HISTOGRAM_BINS,
           sizeof *d->open_run_density_histograms);
  d->open_run_film_lines_per_column =
    calloc(pixels, sizeof *d->open_run_film_lines_per_column);
  d->faint_density_sum_per_column =
    calloc((size_t)pixels, sizeof *d->faint_density_sum_per_column);
  d->faint_film_lines_per_column =
    calloc((size_t)pixels, sizeof *d->faint_film_lines_per_column);
  d->band_block_densities =
    malloc((size_t)(d->image_search_end_column_exclusive -
                    d->image_search_start_column) *
           3 *
           sizeof *d->band_block_densities);
  d->recent_band_block_densities =
    malloc((size_t)get_band_block_count(d) *
           3 *
           (size_t)d->run_ending_gap_lines *
           sizeof *d->recent_band_block_densities);
  d->is_recent_line_mostly_base = calloc((size_t)d->grid_cut_after_lines + 1,
                                         sizeof *d->is_recent_line_mostly_base);
  if(d->open_run_density_histograms == NULL ||
     d->open_run_film_lines_per_column == NULL ||
     d->faint_density_sum_per_column == NULL ||
     d->faint_film_lines_per_column == NULL ||
     d->band_block_densities == NULL ||
     d->recent_band_block_densities == NULL ||
     d->is_recent_line_mostly_base == NULL) {
    ft_free_stream_detector(d);
    return ft_fail(error, "stream detect: out of memory");
  }
  return 0;
}

void ft_free_stream_detector(ft_stream_detector* detector) {
  free(detector->open_run_density_histograms);
  free(detector->open_run_film_lines_per_column);
  free(detector->faint_density_sum_per_column);
  free(detector->faint_film_lines_per_column);
  free(detector->band_block_densities);
  free(detector->recent_band_block_densities);
  free(detector->is_recent_line_mostly_base);
  detector->open_run_density_histograms = NULL;
  detector->open_run_film_lines_per_column = NULL;
  detector->faint_density_sum_per_column = NULL;
  detector->faint_film_lines_per_column = NULL;
  detector->band_block_densities = NULL;
  detector->recent_band_block_densities = NULL;
  detector->is_recent_line_mostly_base = NULL;
}

bool ft_get_stream_base(const ft_stream_detector* detector,
                        float base_transmittance_out[3]) {
  if(detector->base.is_known == false) return false;
  for(uint32_t channel = 0; channel < 3; channel++) {
    base_transmittance_out[channel] =
      (float)pow(10, -detector->base.density[channel]);
  }
  return true;
}

static void set_base_to_median_of_samples(ft_stream_detector* d) {
  float values[FT_STREAM_DETECT_BASE_SAMPLES_MAX];
  for(uint32_t channel = 0; channel < 3; channel++) {
    for(int32_t index = 0; index < d->base.sample_count; index++) {
      values[index] = d->base.sample_ring[index][channel];
    }
    d->base.density[channel] = ft_select_kth_float(values, d->base.sample_count,
                                                   d->base.sample_count / 2);
  }
  d->base.is_known = true;
}

static void push_base_sample(ft_stream_detector* d, const float* densities,
                             bool should_empty_samples_first) {
  if(should_empty_samples_first) {
    d->base.sample_count = 0;
    d->base.sample_next = 0;
  }
  memcpy(d->base.sample_ring[d->base.sample_next], densities,
         sizeof d->base.sample_ring[0]);
  d->base.sample_next = (d->base.sample_next + 1) % d->base_samples_kept_max;
  if(d->base.sample_count < d->base_samples_kept_max) d->base.sample_count++;
  set_base_to_median_of_samples(d);
}

static void start_new_base_on_trial(ft_stream_detector* d,
                                    const float* densities) {
  if(d->is_newest_base_on_trial == false) d->base_before_the_newest = d->base;
  d->is_newest_base_on_trial = true;
  d->newest_base_line = d->lines_fed;
  push_base_sample(d, densities, true);
}

static void trust_newest_base_once_film_goes_on(ft_stream_detector* d,
                                                int64_t line_number) {
  if(line_number - d->newest_base_line >
     LINES_FILM_MUST_GO_ON_AFTER_A_NEW_BASE) {
    d->is_newest_base_on_trial = false;
  }
}

static void drop_newest_base_if_on_trial(ft_stream_detector* d) {
  if(d->is_newest_base_on_trial) d->base = d->base_before_the_newest;
  d->is_newest_base_on_trial = false;
}

static void clear_faint_columns(ft_stream_detector* d) {
  memset(d->faint_density_sum_per_column, 0,
         (size_t)d->pixels * sizeof *d->faint_density_sum_per_column);
  memset(d->faint_film_lines_per_column, 0,
         (size_t)d->pixels * sizeof *d->faint_film_lines_per_column);
}

static void clear_open_run_histograms(ft_stream_detector* d) {
  memset(d->open_run_density_histograms, 0,
         (size_t)d->pixels *
           3 *
           HISTOGRAM_BINS *
           sizeof *d->open_run_density_histograms);
  memset(d->open_run_film_lines_per_column, 0,
         (size_t)d->pixels * sizeof *d->open_run_film_lines_per_column);
  if(d->is_partial_frame_held == false) clear_faint_columns(d);
}

static int64_t count_lines_thinner_than_a_slide_gap(const uint16_t* bins) {
  int64_t count = 0;
  int32_t end_bin =
    (int32_t)(SLIDE_GAP_MIN_DENSITY / HISTOGRAM_BIN_DENSITY + 0.5);
  for(int32_t bin = 0; bin < end_bin; bin++) count += bins[bin];
  return count;
}

static int64_t count_lines_denser_than_the_base(const ft_stream_detector* d,
                                                const uint16_t* bins,
                                                uint32_t channel) {
  int64_t count = 0;
  double base = 0;
  if(d->base.is_known) {
    base = d->base.density[channel];
  } else if(d->has_thinnest_film_density) {
    base = d->thinnest_film_density[channel];
  }
  int32_t first_bin = (int32_t)ceil(
    (base + FT_STREAM_DETECT_GAP_NEAR_BASE_DENSITY) / HISTOGRAM_BIN_DENSITY -
    1e-9);
  for(int32_t bin = first_bin < 0 ? 0 : first_bin; bin < HISTOGRAM_BINS;
      bin++) {
    count += bins[bin];
  }
  return count;
}

static bool is_column_exposed(const ft_stream_detector* d, int32_t column) {
  const uint16_t* histogram =
    d->open_run_density_histograms + (size_t)column * 3 * HISTOGRAM_BINS;
  int64_t valid = d->open_run_film_lines_per_column[column];
  if(valid == 0) return false;
  for(uint32_t channel = 0; channel < 3; channel++) {
    const uint16_t* bins = histogram + channel * HISTOGRAM_BINS;
    int64_t exposed_count = 0;
    if(d->film == FT_FILM_SLIDE) {
      exposed_count = count_lines_thinner_than_a_slide_gap(bins);
    } else {
      exposed_count = count_lines_denser_than_the_base(d, bins, channel);
    }
    if(exposed_count >= EXPOSED_COLUMN_MIN_LINE_SHARE * valid) return true;
  }
  return false;
}

static bool is_column_faintly_exposed(const ft_stream_detector* d,
                                      int32_t column) {
  int32_t valid = d->faint_film_lines_per_column[column];
  return valid > 0 && d->faint_density_sum_per_column[column] / valid -
                          d->bare_film_density >=
                        FAINT_COLUMN_MIN_DENSITY_OVER_BARE_FILM;
}

typedef bool is_picture_column(const ft_stream_detector* d, int32_t column);

static ft_frame_type classify_run(const ft_frame_rules* rules, double length_mm,
                                  bool is_gap_or_grid_at_both_ends) {
  for(uint32_t index = 0; index < rules->length_count; index++) {
    const ft_frame_length* length = &rules->lengths[index];
    bool is_this_length =
      is_gap_or_grid_at_both_ends
        ? length_mm >= length->min_between_gaps_mm &&
            length_mm <= length->max_between_gaps_mm
        : fabs(length_mm - length->nominal_mm) <= FILM_END_LENGTH_TOLERANCE_MM;
    if(is_this_length) return length->type;
  }
  return FT_FRAME_PARTIAL;
}

static int32_t grow_first_column_outward(const ft_stream_detector* d,
                                         is_picture_column* is_picture) {
  int32_t max_unexposed_columns =
    (int32_t)ceil(GROW_MAX_UNEXPOSED_MM / d->axes.mm_per_pixel - 1e-9);
  int32_t first_column = d->band_start_column;
  int32_t unexposed_run = 0;
  for(int32_t column = d->band_start_column - 1;
      column >= d->image_search_start_column &&
      unexposed_run <= max_unexposed_columns;
      column--) {
    if(is_picture(d, column)) {
      first_column = column;
      unexposed_run = 0;
    } else {
      unexposed_run++;
    }
  }
  return first_column;
}

static int32_t grow_end_column_outward(const ft_stream_detector* d,
                                       is_picture_column* is_picture) {
  int32_t max_unexposed_columns =
    (int32_t)ceil(GROW_MAX_UNEXPOSED_MM / d->axes.mm_per_pixel - 1e-9);
  int32_t end_column = d->band_end_column_exclusive;
  int32_t unexposed_run = 0;
  for(int32_t column = d->band_end_column_exclusive;
      column < d->image_search_end_column_exclusive &&
      unexposed_run <= max_unexposed_columns;
      column++) {
    if(is_picture(d, column)) {
      end_column = column + 1;
      unexposed_run = 0;
    } else {
      unexposed_run++;
    }
  }
  return end_column;
}

static uint32_t seal_run(ft_stream_detector* d, int64_t start, int64_t end,
                         bool starts_at_gap_or_grid, bool ends_at_gap_or_grid,
                         bool is_cut_by_grid) {
  const ft_axes* axes = &d->axes;
  double mm_per_line = axes->mm_per_line;
  double length_mm = (end - start) * mm_per_line;

  bool is_film_end_after_short_gap =
    ends_at_gap_or_grid == false &&
    is_cut_by_grid == false &&
    d->last_short_gap_start_line > start &&
    (end - d->last_short_gap_end_line) * mm_per_line < SLIVER_LENGTH_MM;
  if(is_film_end_after_short_gap) {
    end = d->last_short_gap_start_line;
    ends_at_gap_or_grid = true;
    length_mm = (end - start) * mm_per_line;
  }
  if(end <= start) return 0;
  if(is_cut_by_grid == false && length_mm < SLIVER_LENGTH_MM) return 0;
  if(d->frame_count == FT_MAX_FRAMES_PER_STRIP) return 0;

  ft_frame_type type = FT_FRAME_FULL;
  if(is_cut_by_grid == false) {
    type = classify_run(&d->rules, length_mm,
                        starts_at_gap_or_grid && ends_at_gap_or_grid);
  }

  int32_t first_column = grow_first_column_outward(d, is_column_exposed);
  int32_t end_column = grow_end_column_outward(d, is_column_exposed);
  d->last_run_bare_film_end_line = d->bare_film_end_line;
  d->bare_film_end_line = NO_LINE;

  ft_stream_frame* frame = &d->frames[d->frame_count];
  memset(frame, 0, sizeof *frame);
  d->frame_count++;
  frame->index = d->frame_count;
  frame->type = type;
  frame->is_from_grid = is_cut_by_grid;
  frame->run_first_line = start;
  frame->run_end_line_exclusive = end;
  double scan_length_mm = d->holder->end_mm;
  double scan_width_mm = d->holder->width_mm;
  frame->along_start_mm = ft_clamp(axes->line_0_centre_along_mm +
                                     start * mm_per_line -
                                     FT_STREAM_DETECT_PAD_MM,
                                   0, scan_length_mm);
  frame->along_end_mm = ft_clamp(
    axes->line_0_centre_along_mm + end * mm_per_line + FT_STREAM_DETECT_PAD_MM,
    0, scan_length_mm);
  frame->across_start_mm = ft_clamp(axes->pixel_0_centre_across_mm +
                                      first_column * axes->mm_per_pixel -
                                      FT_STREAM_DETECT_PAD_MM,
                                    0, scan_width_mm);
  frame->across_end_mm = ft_clamp(axes->pixel_0_centre_across_mm +
                                    end_column * axes->mm_per_pixel +
                                    FT_STREAM_DETECT_PAD_MM,
                                  0, scan_width_mm);
  d->is_any_frame_from_grid |= is_cut_by_grid;
  return 1;
}

static bool is_off_film(const ft_stream_detector* d, const float* pixel) {
  if(is_open(pixel)) return true;
  if(d->film != FT_FILM_SLIDE && is_dark(pixel)) return true;
  return false;
}

static void add_line_to_open_run_histograms(ft_stream_detector* d,
                                            const float* line) {
  for(int32_t column = d->image_search_start_column;
      column < d->image_search_end_column_exclusive; column++) {
    const float* pixel = line + (size_t)column * 3;
    uint16_t* histogram =
      d->open_run_density_histograms + (size_t)column * 3 * HISTOGRAM_BINS;
    if(is_off_film(d, pixel)) continue;
    if(d->open_run_film_lines_per_column[column] == UINT16_MAX) continue;
    d->open_run_film_lines_per_column[column]++;
    d->faint_film_lines_per_column[column]++;
    for(uint32_t channel = 0; channel < 3; channel++) {
      double density = get_density_floored(pixel[channel]);
      d->faint_density_sum_per_column[column] += density / 3;
      int32_t bin = (int32_t)(density / HISTOGRAM_BIN_DENSITY);
      if(bin < 0) bin = 0;
      if(bin >= HISTOGRAM_BINS) bin = HISTOGRAM_BINS - 1;
      histogram[channel * HISTOGRAM_BINS + bin]++;
    }
  }
}

static void track_thinnest_film_density(ft_stream_detector* d,
                                        const float* percentile3) {
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(d->has_thinnest_film_density == false ||
       percentile3[channel] < d->thinnest_film_density[channel]) {
      d->thinnest_film_density[channel] = percentile3[channel];
    }
  }
  d->has_thinnest_film_density = true;
}

static bool is_latest_line_mostly_base(const ft_stream_detector* d) {
  if(d->base.is_known == false) return false;
  int32_t count = get_band_block_count(d);
  const float* densities = d->recent_band_block_densities +
                           (d->lines_fed % d->run_ending_gap_lines) * 3 * count;
  int32_t base_blocks = 0;
  for(int32_t block = 0; block < count; block++) {
    bool is_near = true;
    for(int32_t channel = 0; channel < 3; channel++) {
      double difference =
        densities[channel * count + block] - d->base.density[channel];
      if(fabs(difference) > FT_STREAM_DETECT_GAP_NEAR_BASE_DENSITY) {
        is_near = false;
      }
    }
    base_blocks += is_near;
  }
  return base_blocks >= UNCLEAR_GAP_MIN_BASE_SHARE * count;
}

static line_kind classify_line_and_update_base(ft_stream_detector* d,
                                               const float* line) {
  int32_t band_pixels = d->band_end_column_exclusive - d->band_start_column;
  int32_t open_count = 0;
  int32_t dark_count = 0;
  for(int32_t column = d->band_start_column;
      column < d->band_end_column_exclusive; column++) {
    const float* pixel = line + (size_t)column * 3;
    open_count += is_open(pixel);
    dark_count += is_dark(pixel);
  }
  if(open_count >= NO_FILM_MIN_OPEN_SHARE * band_pixels) return LINE_NO_FILM;
  if(d->film != FT_FILM_SLIDE &&
     dark_count >= METAL_MIN_DARK_SHARE * band_pixels) {
    return LINE_NO_FILM;
  }

  int32_t block_count = band_pixels / BLOCK_PIXELS;
  int32_t low = block_count * 3 / 100;
  int32_t high = block_count - 1 - block_count * 3 / 100;
  float percentile3[3];
  float percentile50[3];
  float percentile97[3];
  bool is_flat = true;
  for(uint32_t channel = 0; channel < 3; channel++) {
    float* densities = d->band_block_densities + (size_t)channel * block_count;
    for(int32_t block = 0; block < block_count; block++) {
      const float* first =
        line +
        (size_t)(d->band_start_column + block * BLOCK_PIXELS) * 3 +
        channel;
      float sum = 0;
      for(int32_t index = 0; index < BLOCK_PIXELS; index++) {
        sum += first[index * 3];
      }
      densities[block] = (float)get_density_floored(sum / BLOCK_PIXELS);
    }
    memcpy(
      d->recent_band_block_densities +
        ((d->lines_fed % d->run_ending_gap_lines) * 3 + channel) * block_count,
      densities, (size_t)block_count * sizeof *densities);
    percentile3[channel] = ft_select_kth_float(densities, block_count, low);
    percentile97[channel] = ft_select_kth_float(densities, block_count, high);
    percentile50[channel] =
      ft_select_kth_float(densities, block_count, block_count / 2);
    if(percentile97[channel] - percentile3[channel] >
       FLAT_LINE_MAX_PERCENTILE_SPREAD_DENSITY) {
      is_flat = false;
    }
  }

  if(d->film == FT_FILM_SLIDE) {
    bool is_gap = true;
    for(uint32_t channel = 0; channel < 3; channel++) {
      if(!(percentile3[channel] >= SLIDE_GAP_MIN_DENSITY)) is_gap = false;
    }
    if(is_gap) push_base_sample(d, percentile50, false);
    return is_gap ? LINE_GAP : LINE_FRAME;
  }

  if(open_count == 0) track_thinnest_film_density(d, percentile3);
  if(is_flat) {
    double mean_difference = 0;
    bool is_near = true;
    for(uint32_t channel = 0; channel < 3 && d->base.is_known; channel++) {
      double difference = percentile50[channel] - d->base.density[channel];
      mean_difference += difference / 3;
      if(!(fabs(difference) <= FT_STREAM_DETECT_GAP_NEAR_BASE_DENSITY)) {
        is_near = false;
      }
    }
    bool is_new_base =
      d->base.is_known == false ||
      mean_difference < -FT_STREAM_DETECT_GAP_NEAR_BASE_DENSITY;
    if(is_new_base) {
      start_new_base_on_trial(d, percentile50);
    } else if(is_near) {
      push_base_sample(d, percentile50, false);
    }
  }
  d->is_recent_line_mostly_base[get_recent_line_slot(d, d->lines_fed)] =
    is_latest_line_mostly_base(d);
  bool is_gap = d->base.is_known;
  for(uint32_t channel = 0; channel < 3 && is_gap; channel++) {
    double base = d->base.density[channel];
    is_gap =
      percentile3[channel] >= base - FT_STREAM_DETECT_GAP_NEAR_BASE_DENSITY &&
      percentile97[channel] <= base + FT_STREAM_DETECT_GAP_NEAR_BASE_DENSITY;
  }
  return is_gap ? LINE_GAP : LINE_FRAME;
}

static void widen_to_the_faint_columns(const ft_stream_detector* d,
                                       ft_stream_frame* frame) {
  const ft_axes* axes = &d->axes;
  frame->across_start_mm =
    ft_clamp(axes->pixel_0_centre_across_mm +
               grow_first_column_outward(d, is_column_faintly_exposed) *
                 axes->mm_per_pixel -
               FT_STREAM_DETECT_PAD_MM,
             0, frame->across_start_mm);
  frame->across_end_mm =
    ft_clamp(axes->pixel_0_centre_across_mm +
               grow_end_column_outward(d, is_column_faintly_exposed) *
                 axes->mm_per_pixel +
               FT_STREAM_DETECT_PAD_MM,
             frame->across_end_mm, d->holder->width_mm);
}

static float get_latest_gap_spread_density(ft_stream_detector* d) {
  float widest_spread = 0;
  d->latest_gap_density = 0;
  int32_t count = get_band_block_count(d);
  int32_t low = count * 3 / 100;
  for(int32_t channel = 0; channel < 3; channel++) {
    float* means = d->band_block_densities;
    for(int32_t block = 0; block < count; block++) {
      float sum = 0;
      for(int32_t line = 0; line < d->run_ending_gap_lines; line++) {
        sum +=
          d->recent_band_block_densities[(line * 3 + channel) * count + block];
      }
      means[block] = sum / d->run_ending_gap_lines;
      d->latest_gap_density += means[block] / (3 * count);
    }
    float percentile3 = ft_select_kth_float(means, count, low);
    float percentile97 = ft_select_kth_float(means, count, count - 1 - low);
    widest_spread = fmaxf(widest_spread, percentile97 - percentile3);
  }
  return widest_spread;
}

static void note_where_bare_film_ends(ft_stream_detector* d,
                                      float latest_gap_spread) {
  if(d->bare_film_end_line == NO_LINE) {
    if(latest_gap_spread > UNEXPOSED_FILM_MAX_BLOCK_SPREAD_DENSITY) return;
    d->evenest_bare_film_spread_density = latest_gap_spread;
  }
  d->evenest_bare_film_spread_density =
    fminf(d->evenest_bare_film_spread_density, latest_gap_spread);
  if(latest_gap_spread <= BARE_FILM_MAX_TIMES_THE_EVENEST_SPREAD *
                            d->evenest_bare_film_spread_density) {
    d->bare_film_end_line = d->lines_fed;
    d->bare_film_density = d->latest_gap_density;
  }
}

static bool can_a_frame_have_faint_ends(const ft_stream_detector* d) {
  return d->rules.can_faint_film_continue_a_frame && d->film != FT_FILM_SLIDE;
}

static void release_held_frame(ft_stream_detector* d) {
  if(d->is_partial_frame_held) d->frame_count++;
  d->is_partial_frame_held = false;
}

static void hold_last_frame_if_faint_film_can_continue_it(
  ft_stream_detector* d) {
  d->is_partial_frame_held =
    can_a_frame_have_faint_ends(d) &&
    d->frames[d->frame_count - 1].type == FT_FRAME_PARTIAL;
  d->is_held_frame_started_at_gap_or_cut = d->is_open_run_started_at_gap_or_cut;
  if(d->is_partial_frame_held) d->frame_count--;
}

static void end_held_frame(ft_stream_detector* d, int64_t end,
                           bool ends_at_gap) {
  ft_stream_frame* frame = &d->frames[d->frame_count];
  const ft_axes* axes = &d->axes;
  int64_t start = frame->run_first_line;
  ft_frame_type type =
    classify_run(&d->rules, (end - start) * axes->mm_per_line,
                 d->is_held_frame_started_at_gap_or_cut && ends_at_gap);
  if(type == FT_FRAME_PARTIAL && d->last_run_bare_film_end_line != NO_LINE) {
    start = d->last_run_bare_film_end_line;
    type =
      classify_run(&d->rules, (end - start) * axes->mm_per_line, ends_at_gap);
  }
  if(type != FT_FRAME_PARTIAL) {
    frame->type = type;
    frame->run_first_line = start;
    frame->run_end_line_exclusive = end;
    frame->along_start_mm = ft_clamp(axes->line_0_centre_along_mm +
                                       start * axes->mm_per_line -
                                       FT_STREAM_DETECT_PAD_MM,
                                     0, d->holder->end_mm);
    frame->along_end_mm = ft_clamp(axes->line_0_centre_along_mm +
                                     end * axes->mm_per_line +
                                     FT_STREAM_DETECT_PAD_MM,
                                   0, d->holder->end_mm);
    widen_to_the_faint_columns(d, frame);
  }
  release_held_frame(d);
}

static void end_open_run_at_film_end(ft_stream_detector* d,
                                     int64_t film_end_line) {
  if(d->open_run_start_line >= 0) {
    int64_t end =
      d->gap_streak_lines > 0 ? d->gap_streak_start_line : film_end_line;
    uint32_t sealed =
      seal_run(d, d->open_run_start_line, end,
               d->is_open_run_started_at_gap_or_cut, false, false);
    if(sealed > 0) hold_last_frame_if_faint_film_can_continue_it(d);
  }
  if(d->is_partial_frame_held) {
    end_held_frame(d, d->frames[d->frame_count].run_end_line_exclusive, false);
  }
  d->open_run_start_line = NO_LINE;
  d->gap_streak_lines = 0;
  d->bare_film_end_line = NO_LINE;
}

typedef struct unclear_gap {
  int64_t start_line;
  int64_t end_line_exclusive;
} unclear_gap;

static unclear_gap find_longest_unclear_gap_where_a_frame_can_end(
  const ft_stream_detector* d, int64_t line_number) {
  unclear_gap longest = {NO_LINE, NO_LINE};
  int64_t first_line =
    d->open_run_start_line +
    (int64_t)(d->rules.lengths[0].min_between_gaps_mm / d->axes.mm_per_line);
  int64_t gap_start_line = first_line;
  for(int64_t line = first_line; line <= line_number; line++) {
    if(d->is_recent_line_mostly_base[get_recent_line_slot(d, line)]) continue;
    int64_t gap_lines = line - gap_start_line;
    double frame_mm =
      (gap_start_line - d->open_run_start_line) * d->axes.mm_per_line;
    if(gap_lines >= UNCLEAR_GAP_MIN_LINES &&
       gap_lines > longest.end_line_exclusive - longest.start_line &&
       classify_run(&d->rules, frame_mm, true) != FT_FRAME_PARTIAL) {
      longest.start_line = gap_start_line;
      longest.end_line_exclusive = line;
    }
    gap_start_line = line + 1;
  }
  return longest;
}

static void cut_run_past_the_grid(ft_stream_detector* d, int64_t line_number) {
  unclear_gap gap =
    find_longest_unclear_gap_where_a_frame_can_end(d, line_number);
  bool is_cut_by_grid = gap.start_line == NO_LINE;
  if(is_cut_by_grid) {
    int64_t cut = d->open_run_start_line + d->grid_cut_at_lines_from_run_start;
    gap.start_line = cut;
    gap.end_line_exclusive = cut;
  }
  seal_run(d, d->open_run_start_line, gap.start_line, true, true,
           is_cut_by_grid);
  d->open_run_start_line = gap.end_line_exclusive;
  d->is_open_run_started_at_gap_or_cut = true;
  clear_open_run_histograms(d);
}

uint32_t ft_detect_stream_line(ft_stream_detector* detector,
                               const float* line_transmittance_rgb) {
  ft_stream_detector* d = detector;
  const float* line = line_transmittance_rgb;
  line_kind kind = classify_line_and_update_base(d, line);
  int64_t line_number = d->lines_fed;
  d->lines_fed++;
  trust_newest_base_once_film_goes_on(d, line_number);
  uint32_t sealed_before = d->frame_count;

  switch(kind) {
    case LINE_NO_FILM:
      drop_newest_base_if_on_trial(d);
      end_open_run_at_film_end(d, line_number);
      d->is_last_run_ended_by_gap = false;
      return d->frame_count - sealed_before;
    case LINE_GAP:
      if(d->gap_streak_lines == 0) d->gap_streak_start_line = line_number;
      d->gap_streak_lines++;
      if(d->gap_streak_lines == d->run_ending_gap_lines) {
        if(d->open_run_start_line >= 0) {
          uint32_t sealed =
            seal_run(d, d->open_run_start_line, d->gap_streak_start_line,
                     d->is_open_run_started_at_gap_or_cut, true, false);
          if(sealed > 0) hold_last_frame_if_faint_film_can_continue_it(d);
        }
        d->open_run_start_line = NO_LINE;
        d->is_last_run_ended_by_gap = true;
      }
      if(d->gap_streak_lines >= d->run_ending_gap_lines &&
         can_a_frame_have_faint_ends(d)) {
        float spread = get_latest_gap_spread_density(d);
        if(d->is_partial_frame_held &&
           spread <= UNEXPOSED_FILM_MAX_BLOCK_SPREAD_DENSITY) {
          d->bare_film_density = d->latest_gap_density;
          end_held_frame(d, d->lines_fed - d->run_ending_gap_lines, true);
        }
        if(d->is_partial_frame_held == false) {
          note_where_bare_film_ends(d, spread);
        }
      }
      return d->frame_count - sealed_before;
    case LINE_FRAME:
      break;
  }

  bool has_short_gap_just_ended =
    d->open_run_start_line >= 0 && d->gap_streak_lines >= d->short_gap_lines;
  if(has_short_gap_just_ended) {
    bool is_frame_edge_at_film_start =
      d->is_open_run_started_at_gap_or_cut == false &&
      (d->gap_streak_start_line - d->open_run_start_line) *
          d->axes.mm_per_line <
        SLIVER_LENGTH_MM;
    if(is_frame_edge_at_film_start) {
      d->open_run_start_line = NO_LINE;
    } else {
      d->last_short_gap_start_line = d->gap_streak_start_line;
      d->last_short_gap_end_line = line_number;
    }
  }
  if(d->open_run_start_line < 0) {
    d->is_open_run_started_at_gap_or_cut =
      d->is_last_run_ended_by_gap || d->gap_streak_lines >= d->short_gap_lines;
    d->open_run_start_line = line_number;
    d->last_short_gap_start_line = NO_LINE;
    d->last_short_gap_end_line = NO_LINE;
    clear_open_run_histograms(d);
  }
  d->gap_streak_lines = 0;
  add_line_to_open_run_histograms(d, line);
  bool is_run_a_sliver =
    (line_number + 1 - d->open_run_start_line) * d->axes.mm_per_line <
    SLIVER_LENGTH_MM;
  if(is_run_a_sliver == false && d->is_partial_frame_held) {
    release_held_frame(d);
    clear_faint_columns(d);
  }
  bool is_run_past_the_grid =
    line_number + 1 - d->open_run_start_line > d->grid_cut_after_lines;
  if(is_run_past_the_grid) cut_run_past_the_grid(d, line_number);
  return d->frame_count - sealed_before;
}

uint32_t ft_end_stream_detection(ft_stream_detector* detector) {
  ft_stream_detector* d = detector;
  uint32_t sealed_before = d->frame_count;
  end_open_run_at_film_end(d, d->lines_fed);
  return d->frame_count - sealed_before;
}

void ft_convert_layout_to_job(const ft_layout* layout, const ft_holder* holder,
                              ft_film film, double ppi, ft_job* job) {
  memset(job, 0, sizeof *job);
  snprintf(job->holder_type, sizeof job->holder_type, "%s", holder->id);
  job->film = film;
  job->focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  for(uint32_t channel = 0; channel < 3; channel++) {
    double transmittance = layout->base_transmittance[channel];
    if(!(transmittance > FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
      transmittance = FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
    }
    job->base_or_slide_black_density[channel] =
      ft_clamp(-log10(transmittance), 0, JOB_MAX_FILM_BASE_DENSITY);
  }
  job->has_film_base = true;
  for(uint32_t index = 0;
      index < layout->frame_count && index < FT_MAX_FRAMES_PER_STRIP; index++) {
    const ft_detected_frame* detected = &layout->frames[index];
    ft_job_frame* frame = &job->frames[job->frame_count];
    job->frame_count++;
    double along_start = ft_clamp(detected->along_start_mm, 0, holder->end_mm);
    double along_end = ft_clamp(detected->along_end_mm, 0, holder->end_mm);
    double across_start =
      ft_clamp(detected->across_start_mm, 0, holder->width_mm);
    double across_end = ft_clamp(detected->across_end_mm, 0, holder->width_mm);
    frame->number = detected->index;
    frame->type = detected->type;
    frame->is_included = true;
    frame->output_ppi = ppi;
    frame->along_start_mm = along_start;
    frame->along_length_mm = along_end - along_start;
    frame->across_start_mm = across_start;
    frame->across_width_mm = across_end - across_start;
    frame->is_detection_unsure = detected->is_detection_unsure;
  }
}
