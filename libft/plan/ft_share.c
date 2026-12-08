/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_share.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_plan.h"

#define MM_PER_INCH 25.4
#define MIN_TARGET_PIXELS 100
#define MAX_TARGET_PIXELS 20000
#define MAX_MARGIN_MM 10
#define COMPARE_TOLERANCE 1e-9
#define SCALE_TOLERANCE_PPI 1e-6
#define MIN_SCAN_PPI 525
#define MAX_BIN 12

static const int32_t BINS_LARGEST_FIRST[] = {12, 6, 4, 3, 2, 1};
#define BIN_COUNT (sizeof BINS_LARGEST_FIRST / sizeof BINS_LARGEST_FIRST[0])

void ft_init_share_options(ft_share_options* options,
                           double holder_scan_length_mm) {
  memset(options, 0, sizeof *options);
  options->target_long_side_pixels = FT_SHARE_DEFAULT_LONG_SIDE_PIXELS;
  options->window_end_margin_mm = FT_SHARE_CREEP_MARGIN_ALONG_MM;
  options->holder_scan_length_mm = holder_scan_length_mm;
}

static double get_own_long_side_mm(const ft_share_frame* frame) {
  return frame->length_mm > frame->width_mm ? frame->length_mm
                                            : frame->width_mm;
}

double ft_get_share_long_side_mm(const ft_share_frame* frame,
                                 bool every_frame_at_strip_ppi) {
  if(every_frame_at_strip_ppi) return FT_SHARE_FULL_FRAME_LONG_MM;
  return get_own_long_side_mm(frame);
}

double ft_get_share_ppi_needed(const ft_share_frame* frames,
                               uint32_t frame_count,
                               const ft_share_options* options) {
  double needed = 0;
  for(uint32_t index = 0; index < frame_count; index++) {
    double long_mm = ft_get_share_long_side_mm(
      &frames[index], options->every_frame_at_strip_ppi);
    double ppi = long_mm > 0
                   ? options->target_long_side_pixels / (long_mm / MM_PER_INCH)
                   : 0;
    if(ppi > needed) needed = ppi;
  }
  return ceil(needed - COMPARE_TOLERANCE);
}

static void make_window_with_margins_clipped_to_holder(
  const ft_share_frame* frames, const ft_share_options* options, uint32_t first,
  uint32_t last, ft_share_window* window) {
  double start = frames[first].along_start_mm - options->window_end_margin_mm;
  double end = frames[last].along_start_mm +
               frames[last].length_mm +
               options->window_end_margin_mm;
  if(start < 0) start = 0;
  if(end > options->holder_scan_length_mm) {
    end = options->holder_scan_length_mm;
  }
  window->along_start_mm = start;
  window->along_length_mm = end - start;
  window->first_selected_frame = first;
  window->last_selected_frame = last;
}

static int32_t check_share_input(const ft_share_frame* frames,
                                 uint32_t frame_count,
                                 const ft_share_options* options,
                                 ft_err* error) {
  if(frame_count < 1 || frame_count > FT_MAX_FRAMES_PER_STRIP) {
    return ft_fail(error, "share: %u frames selected (1..%d)",
                   (unsigned)frame_count, FT_MAX_FRAMES_PER_STRIP);
  }
  bool are_options_valid =
    options->target_long_side_pixels >= MIN_TARGET_PIXELS &&
    options->target_long_side_pixels <= MAX_TARGET_PIXELS &&
    options->window_end_margin_mm >= 0 &&
    options->window_end_margin_mm <= MAX_MARGIN_MM &&
    options->holder_scan_length_mm > 0;
  if(are_options_valid == false) return ft_fail(error, "share: bad options");
  for(uint32_t index = 0; index < frame_count; index++) {
    const ft_share_frame* frame = &frames[index];
    bool is_inside = frame->length_mm > 0 &&
                     frame->width_mm > 0 &&
                     frame->along_start_mm >= 0 &&
                     frame->along_start_mm + frame->length_mm <=
                       options->holder_scan_length_mm;
    if(is_inside == false) {
      return ft_fail(error, "share: frame %u outside the holder",
                     (unsigned)frame->job_frame_number);
    }
    if(index == 0) continue;
    const ft_share_frame* previous = &frames[index - 1];
    if(!(frame->along_start_mm >=
         previous->along_start_mm + previous->length_mm - COMPARE_TOLERANCE)) {
      return ft_fail(error, "share: frame %u overlaps or precedes frame %u",
                     (unsigned)frame->job_frame_number,
                     (unsigned)previous->job_frame_number);
    }
  }
  return 0;
}

static bool is_bin_usable(int32_t bin, double scale_ppi) {
  bool does_bin_divide_12 = bin >= 1 && bin <= MAX_BIN && MAX_BIN % bin == 0;
  return does_bin_divide_12 &&
         scale_ppi >= FT_CURVE_TRUSTED_MIN_SCALE_PPI - SCALE_TOLERANCE_PPI &&
         scale_ppi <= FT_SCALE_MAX_PPI + SCALE_TOLERANCE_PPI;
}

static void reverse_windows_into_strip_order(ft_share_estimate* estimate) {
  uint32_t window_count = estimate->window_count;
  for(uint32_t index = 0; index < window_count / 2; index++) {
    ft_share_window swap = estimate->windows[index];
    estimate->windows[index] = estimate->windows[window_count - 1 - index];
    estimate->windows[window_count - 1 - index] = swap;
  }
}

int32_t ft_estimate_share(const ft_share_frame* selected_frames_ascending,
                          uint32_t frame_count, const ft_share_options* options,
                          double ppi, int32_t bin, const ft_lens* lens,
                          ft_share_estimate* estimate, ft_err* error) {
  const ft_share_frame* frames = selected_frames_ascending;
  if(check_share_input(frames, frame_count, options, error) != 0) return -1;
  double scale_ppi = ppi * bin;
  if(is_bin_usable(bin, scale_ppi) == false) {
    return ft_fail(
      error, "share: %g ppi x bin %d = optics %g, outside %.0f..%.0f", ppi,
      (int)bin, scale_ppi, FT_CURVE_TRUSTED_MIN_SCALE_PPI, FT_SCALE_MAX_PPI);
  }
  memset(estimate, 0, sizeof *estimate);
  estimate->ppi = ppi;
  estimate->bin = bin;
  estimate->optical_scale_ppi = scale_ppi;
  estimate->relative_light = ft_estimate_relative_light(lens, scale_ppi);

  double cheapest_seconds_of_first_n[FT_MAX_FRAMES_PER_STRIP + 1];
  uint32_t last_window_start_of_first_n[FT_MAX_FRAMES_PER_STRIP + 1];
  cheapest_seconds_of_first_n[0] = 0;
  for(uint32_t end = 1; end <= frame_count; end++) {
    cheapest_seconds_of_first_n[end] = HUGE_VAL;
    for(uint32_t start = 0; start < end; start++) {
      ft_share_window window;
      make_window_with_margins_clipped_to_holder(frames, options, start,
                                                 end - 1, &window);
      double seconds =
        cheapest_seconds_of_first_n[start] +
        ft_estimate_scan_seconds(ppi, (uint32_t)bin, window.along_length_mm);
      if(seconds < cheapest_seconds_of_first_n[end] - COMPARE_TOLERANCE) {
        cheapest_seconds_of_first_n[end] = seconds;
        last_window_start_of_first_n[end] = start;
      }
    }
  }
  estimate->scan_seconds = cheapest_seconds_of_first_n[frame_count];
  uint32_t window_count = 0;
  for(uint32_t end = frame_count; end > 0;
      end = last_window_start_of_first_n[end]) {
    make_window_with_margins_clipped_to_holder(
      frames, options, last_window_start_of_first_n[end], end - 1,
      &estimate->windows[window_count]);
    window_count++;
  }
  estimate->window_count = window_count;
  double one_bracket_seconds =
    FT_SHARE_FOCUS_BRACKET_CROPS * FT_SHARE_FOCUS_CROP_SECONDS;
  estimate->focus_seconds = window_count > 0 ? one_bracket_seconds : 0;
  estimate->total_seconds = estimate->scan_seconds + estimate->focus_seconds;
  reverse_windows_into_strip_order(estimate);
  return 0;
}

int32_t ft_find_share_candidates(const ft_share_frame* frames,
                                 uint32_t frame_count,
                                 const ft_share_options* options,
                                 const ft_lens* lens,
                                 ft_share_estimate candidates[6],
                                 ft_err* error) {
  if(frame_count < 1) return ft_fail(error, "share: no frames selected");
  double needed = ft_get_share_ppi_needed(frames, frame_count, options);
  if(!(needed > 0)) return ft_fail(error, "share: frames have no size");
  int32_t candidate_count = 0;
  for(size_t index = 0; index < BIN_COUNT; index++) {
    int32_t bin = BINS_LARGEST_FIRST[index];
    double ppi = needed;
    double lowest_ppi_in_focus_range =
      ceil(FT_CURVE_TRUSTED_MIN_SCALE_PPI / bin - COMPARE_TOLERANCE);
    if(ppi < lowest_ppi_in_focus_range) ppi = lowest_ppi_in_focus_range;
    if(ppi < MIN_SCAN_PPI ||
       ppi * bin > FT_SCALE_MAX_PPI + SCALE_TOLERANCE_PPI) {
      continue;
    }
    if(ft_estimate_share(frames, frame_count, options, ppi, bin, lens,
                         &candidates[candidate_count], error) != 0) {
      return -1;
    }
    candidate_count++;
  }
  if(candidate_count == 0) {
    return ft_fail(error, "share: %g ppi is beyond the optics (max %.0f)",
                   needed, FT_SCALE_MAX_PPI);
  }
  return candidate_count;
}

uint32_t ft_pick_most_light(const ft_share_estimate* candidates,
                            uint32_t candidate_count) {
  uint32_t best = 0;
  for(uint32_t index = 1; index < candidate_count; index++) {
    const ft_share_estimate* candidate = &candidates[index];
    double best_light = candidates[best].relative_light;
    bool has_more_light =
      candidate->relative_light > best_light + COMPARE_TOLERANCE;
    bool is_tie_but_faster =
      fabs(candidate->relative_light - best_light) <= COMPARE_TOLERANCE &&
      candidate->total_seconds < candidates[best].total_seconds;
    if(has_more_light || is_tie_but_faster) best = index;
  }
  return best;
}

uint32_t ft_pick_fastest(const ft_share_estimate* candidates,
                         uint32_t candidate_count) {
  uint32_t best = 0;
  for(uint32_t index = 1; index < candidate_count; index++) {
    const ft_share_estimate* candidate = &candidates[index];
    double best_seconds = candidates[best].total_seconds;
    bool is_faster =
      candidate->total_seconds < best_seconds - COMPARE_TOLERANCE;
    bool is_tie_but_more_light =
      fabs(candidate->total_seconds - best_seconds) <= COMPARE_TOLERANCE &&
      candidate->relative_light > candidates[best].relative_light;
    if(is_faster || is_tie_but_more_light) best = index;
  }
  return best;
}

static ft_share_frame make_share_frame_from_job_frame(
  const ft_job_frame* frame) {
  ft_share_frame share = {.job_frame_number = frame->number,
                          .type = frame->type,
                          .along_start_mm = frame->along_start_mm,
                          .length_mm = frame->along_length_mm,
                          .across_start_mm = frame->across_start_mm,
                          .width_mm = frame->across_width_mm};
  return share;
}

static uint32_t find_window_index_holding(const ft_share_estimate* estimate,
                                          uint32_t selected_index) {
  uint32_t window = 0;
  while(window < estimate->window_count &&
        selected_index > estimate->windows[window].last_selected_frame) {
    window++;
  }
  return window;
}

int32_t ft_plan_share_sizes(ft_job* job,
                            const double* target_pixels_per_job_frame_or_0,
                            bool every_frame_at_strip_ppi, const ft_lens* lens,
                            double scan_length_mm, ft_err* error) {
  ft_share_frame selected_in_strip_order[FT_MAX_FRAMES_PER_STRIP];
  double targets[FT_MAX_FRAMES_PER_STRIP];
  bool probes[FT_MAX_FRAMES_PER_STRIP];
  bool speeds_over_dmax[FT_MAX_FRAMES_PER_STRIP];
  bool hdrs[FT_MAX_FRAMES_PER_STRIP];
  double smallest_target = 0;
  uint32_t selected_count = 0;
  for(uint32_t index = 0; index < job->frame_count; index++) {
    const ft_job_frame* frame = &job->frames[index];
    double target = target_pixels_per_job_frame_or_0[index];
    if(target == 0) continue;
    if(!(target >= MIN_TARGET_PIXELS && target <= MAX_TARGET_PIXELS)) {
      return ft_fail(error,
                     "share: frame %u: %g px is out of range (100..20000)",
                     (unsigned)frame->number, target);
    }
    ft_share_frame share = make_share_frame_from_job_frame(frame);
    uint32_t position = selected_count;
    while(position > 0 && selected_in_strip_order[position - 1].along_start_mm >
                            share.along_start_mm) {
      selected_in_strip_order[position] = selected_in_strip_order[position - 1];
      targets[position] = targets[position - 1];
      probes[position] = probes[position - 1];
      speeds_over_dmax[position] = speeds_over_dmax[position - 1];
      hdrs[position] = hdrs[position - 1];
      position--;
    }
    selected_in_strip_order[position] = share;
    targets[position] = target;
    probes[position] = frame->has_focus_probe_before_window;
    speeds_over_dmax[position] = frame->prefers_speed_over_dmax;
    hdrs[position] = frame->wants_hdr;
    selected_count++;
    if(smallest_target == 0 || target < smallest_target) {
      smallest_target = target;
    }
  }
  if(selected_count == 0) return ft_fail(error, "share: no frames selected");
  for(uint32_t index = 0; index < job->frame_count; index++) {
    job->frames[index].is_included = false;
    job->frames[index].share_group_or_0 = 0;
    job->frames[index].share_long_side_pixels_or_0 = 0;
  }

  int32_t group_count = 0;
  ft_share_estimate candidates[6];
  uint32_t run_end;
  for(uint32_t run_start = 0; run_start < selected_count;
      run_start = run_end + 1) {
    run_end = run_start;
    bool is_run_of_its_own = probes[run_start] || hdrs[run_start];
    while(is_run_of_its_own == false &&
          run_end + 1 < selected_count &&
          targets[run_end + 1] == targets[run_start] &&
          probes[run_end + 1] == probes[run_start] &&
          speeds_over_dmax[run_end + 1] == speeds_over_dmax[run_start] &&
          hdrs[run_end + 1] == false) {
      run_end++;
    }
    ft_share_options options;
    ft_init_share_options(&options, scan_length_mm);
    options.target_long_side_pixels = targets[run_start];
    options.every_frame_at_strip_ppi = every_frame_at_strip_ppi;
    int32_t candidate_count = ft_find_share_candidates(
      selected_in_strip_order + run_start, run_end - run_start + 1, &options,
      lens, candidates, error);
    if(candidate_count < 1) return -1;
    uint32_t picked =
      speeds_over_dmax[run_start]
        ? ft_pick_fastest(candidates, (uint32_t)candidate_count)
        : ft_pick_most_light(candidates, (uint32_t)candidate_count);
    const ft_share_estimate* estimate = &candidates[picked];
    for(uint32_t chosen = run_start; chosen <= run_end; chosen++) {
      uint32_t window = find_window_index_holding(estimate, chosen - run_start);
      for(uint32_t index = 0; index < job->frame_count; index++) {
        ft_job_frame* frame = &job->frames[index];
        if(frame->number != selected_in_strip_order[chosen].job_frame_number) {
          continue;
        }
        frame->is_included = true;
        frame->output_ppi = estimate->ppi;
        frame->bin_or_0_fastest = estimate->bin;
        frame->share_group_or_0 = group_count + (int32_t)window + 1;
        bool is_the_strips_size = targets[run_start] == smallest_target;
        frame->share_long_side_pixels_or_0 =
          is_the_strips_size ? 0 : targets[run_start];
      }
    }
    group_count += (int32_t)estimate->window_count;
  }
  job->share_long_side_pixels_or_0 = smallest_target;
  job->every_frame_at_strip_ppi = every_frame_at_strip_ppi;
  job->focus_mode = FT_FOCUS_PER_FRAME;
  job->shifted_focus_offset_steps = 0;
  return group_count;
}

int32_t ft_get_share_group_window(const ft_job* job, int32_t group,
                                  const ft_share_options* options,
                                  double* start_mm, double* length_mm) {
  double start = HUGE_VAL;
  double end = -HUGE_VAL;
  for(uint32_t index = 0; index < job->frame_count; index++) {
    const ft_job_frame* frame = &job->frames[index];
    if(frame->is_included == false || frame->share_group_or_0 != group)
      continue;
    if(frame->along_start_mm < start) start = frame->along_start_mm;
    if(frame->along_start_mm + frame->along_length_mm > end) {
      end = frame->along_start_mm + frame->along_length_mm;
    }
  }
  if(start > end) return -1;
  start -= options->window_end_margin_mm;
  end += options->window_end_margin_mm;
  if(start < 0) start = 0;
  if(end > options->holder_scan_length_mm) {
    end = options->holder_scan_length_mm;
  }
  *start_mm = start;
  *length_mm = end - start;
  return 0;
}
