/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_frames.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_holder.h"
#include "ft_plan.h"
#include "ft_preview.h"
#include "ft_scan_plan.h"
#include "ft_scan_request.h"
#include "qx_json.h"
#include "qx_meta.h"

#define FRAME_MIN_ALONG_MM 3.0
#define FRAME_MIN_ACROSS_MM (FT_FOCUS_BAND_MIN_WIDTH_MM + 1.0)
#define TOUCH_TOLERANCE_MM 1e-6
#define TAKEN_FRAME_INDEX 0
#define MATCH_MIN_AREA_FRACTION 0.5
#define SAME_WINDOW_MM 6e-4
#define JOB_TEXT_GRID_PER_MM 1000
#define PAGE_PLANS_EVERY_FRAME_AT_STRIP_PPI true
#define SHIFT_KEY_BYTES 80

static int32_t parse_job(const char* text, size_t length, ft_job* job,
                         ft_err* error_or_null) {
  static ft_job parsed;
  if(ft_parse_job(&parsed, text, length, error_or_null)) return -1;
  *job = parsed;
  return 0;
}

static void clear_frame_plan_fields(ft_job_frame* frame) {
  frame->scan_or_0 = 0;
  frame->target_long_side_pixels_or_0 = 0;
}

static void keep_only_the_base(ft_job* job) {
  job->target_long_side_pixels_or_0 = 0;
  for(uint32_t index = 0; index < job->frame_count; index++)
    clear_frame_plan_fields(&job->frames[index]);
}

static int32_t fail_without_a_job(ft_err* error_or_null) {
  return ft_fail(error_or_null, "no strip.job");
}

int32_t qx_frames_load(qx_frames* frames, const char* text, size_t length,
                       ft_err* error_or_null) {
  if(parse_job(text, length, &frames->base, error_or_null)) return -1;
  keep_only_the_base(&frames->base);
  frames->film_base_generation++;
  frames->has_base = true;
  frames->has_plan = false;
  return 0;
}

int32_t qx_frames_load_plan(qx_frames* frames, const char* text, size_t length,
                            ft_err* error_or_null) {
  if(parse_job(text, length, &frames->plan, error_or_null)) return -1;
  frames->has_plan = true;
  return 0;
}

void qx_frames_begin_strip(qx_frames* frames, const char* holder_type_id,
                           ft_film film, uint32_t first_frame_number) {
  memset(&frames->base, 0, sizeof frames->base);
  frames->film_base_generation++;
  snprintf(frames->base.holder_type, sizeof frames->base.holder_type, "%s",
           holder_type_id);
  frames->base.film = film;
  frames->base.focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  frames->base.every_frame_at_strip_ppi = PAGE_PLANS_EVERY_FRAME_AT_STRIP_PPI;
  frames->first_frame_number = first_frame_number;
  frames->base.next_frame_number = first_frame_number;
  frames->has_base = true;
  frames->has_plan = false;
}

const ft_job* qx_frames_base_or_null(const qx_frames* frames) {
  return frames->has_base ? &frames->base : NULL;
}

const ft_job* qx_frames_plan_or_null(const qx_frames* frames) {
  return frames->has_plan ? &frames->plan : NULL;
}

const ft_job* qx_frames_plan_else_base_or_null(const qx_frames* frames) {
  return frames->has_plan   ? &frames->plan
         : frames->has_base ? &frames->base
                            : NULL;
}

void qx_frames_forget_plan(qx_frames* frames) { frames->has_plan = false; }

int32_t qx_frames_find_slot_or_minus1(const ft_job* job, int32_t frame) {
  int32_t i;
  for(i = 0;
      i < (int32_t)job->frame_count && (int32_t)job->frames[i].number != frame;
      i++);
  return i < (int32_t)job->frame_count ? i : -1;
}

static void sort_frames_into_strip_order(ft_job* job) {
  for(uint32_t i = 1; i < job->frame_count; i++) {
    ft_job_frame frame = job->frames[i];
    uint32_t k = i;
    while(k > 0 &&
          (job->frames[k - 1].along_start_mm > frame.along_start_mm ||
           (job->frames[k - 1].along_start_mm == frame.along_start_mm &&
            job->frames[k - 1].number > frame.number))) {
      job->frames[k] = job->frames[k - 1];
      k--;
    }
    job->frames[k] = frame;
  }
}

static void copy_base_in_strip_order(const qx_frames* frames, ft_job* job) {
  *job = frames->base;
  sort_frames_into_strip_order(job);
}

void qx_frames_preview_axes_else_on(const char* preview_meta,
                                    size_t meta_length,
                                    int32_t ccd_centre_pixel,
                                    const ft_holder* strip_holder_or_null,
                                    ft_axes* axes) {
  long x = qx_meta_whole_number_or_minus1(preview_meta, meta_length, "x");
  double ppi = qx_meta_number_or_minus1(preview_meta, meta_length, "ppi");
  char holder_id[FT_HOLDER_ID_MAX];
  const ft_holder* holder_or_null =
    qx_meta_text(preview_meta, meta_length, "holder", holder_id,
                 sizeof holder_id)
      ? ft_find_holder(holder_id)
      : NULL;
  if(holder_or_null == NULL) holder_or_null = strip_holder_or_null;
  ft_preview preview = *ft_find_preview("standard");
  if(ppi > 0) preview.ppi_along_and_across = ppi;
  ft_get_preview_axes(&preview, holder_or_null,
                      x >= 0 ? x : FT_PREVIEW_FIRST_PIXEL, ccd_centre_pixel,
                      axes);
}

static void get_strip_preview_axes(const qx_frames* frames, const ft_lens* lens,
                                   const char* preview_meta, size_t meta_length,
                                   ft_axes* axes) {
  qx_frames_preview_axes_else_on(
    preview_meta, meta_length, lens->ccd_centre_pixel,
    ft_find_holder(frames->base.holder_type), axes);
}

static double round_to_job_text_grid_mm(double mm) {
  return round(mm * JOB_TEXT_GRID_PER_MM) / JOB_TEXT_GRID_PER_MM;
}

static void preview_box_to_holder_mm(const ft_axes* axes, const double* box,
                                     ft_job_frame* frame) {
  double along = round_to_job_text_grid_mm(axes->line_0_centre_along_mm +
                                           box[0] * axes->mm_per_line);
  double across = round_to_job_text_grid_mm(axes->pixel_0_centre_across_mm +
                                            box[1] * axes->mm_per_pixel);
  frame->along_start_mm = along;
  frame->across_start_mm = across;
  frame->along_length_mm =
    round_to_job_text_grid_mm(along + box[2] * axes->mm_per_line) - along;
  frame->across_width_mm =
    round_to_job_text_grid_mm(across + box[3] * axes->mm_per_pixel) - across;
}

static double preview_along_to_holder_mm(const ft_axes* axes, double x) {
  return axes->line_0_centre_along_mm + x * axes->mm_per_line;
}

static double overlap_mm(double a_start, double a_length, double b_start,
                         double b_length) {
  double low = a_start > b_start ? a_start : b_start;
  double high = a_start + a_length < b_start + b_length ? a_start + a_length
                                                        : b_start + b_length;
  return high - low;
}

static double along_overlap_mm(const ft_job_frame* a, const ft_job_frame* b) {
  return overlap_mm(a->along_start_mm, a->along_length_mm, b->along_start_mm,
                    b->along_length_mm);
}

static double across_overlap_mm(const ft_job_frame* a, const ft_job_frame* b) {
  return overlap_mm(a->across_start_mm, a->across_width_mm, b->across_start_mm,
                    b->across_width_mm);
}

static bool frames_overlap(const ft_job_frame* a, const ft_job_frame* b) {
  return along_overlap_mm(a, b) > TOUCH_TOLERANCE_MM &&
         across_overlap_mm(a, b) > TOUCH_TOLERANCE_MM;
}

static double overlap_area_mm2(const ft_job_frame* a, const ft_job_frame* b) {
  double along = along_overlap_mm(a, b), across = across_overlap_mm(a, b);
  return along <= 0 || across <= 0 ? 0 : along * across;
}

static int compare_doubles_for_qsort(const void* a, const void* b) {
  double first = *(const double*)a, second = *(const double*)b;
  return (first > second) - (first < second);
}

static double median_sorting_in_place(double* values, int32_t count) {
  qsort(values, (size_t)count, sizeof *values, compare_doubles_for_qsort);
  return count % 2 == 1 ? values[count / 2]
                        : 0.5 * (values[count / 2 - 1] + values[count / 2]);
}

typedef enum frame_fit { FIT_OK, FIT_TOO_SMALL, FIT_OVERLAP } frame_fit;

typedef struct frame_said {
  char words[QX_FRAMES_LABEL_BYTES + sizeof "the new frame"];
} frame_said;

static frame_said say_frame(const qx_frames* frames, int32_t frame) {
  frame_said said;
  for(int32_t i = 0; i < frames->label_count; i++) {
    if(frames->labels[i].frame != frame) continue;
    snprintf(said.words, sizeof said.words, "frame %s", frames->labels[i].text);
    return said;
  }
  if(frames->label_count > 0)
    snprintf(said.words, sizeof said.words, "the new frame");
  else
    snprintf(said.words, sizeof said.words, "frame %d", (int)frame);
  return said;
}

static int32_t fail_not_in_the_job(const qx_frames* frames, int32_t frame,
                                   ft_err* error_or_null) {
  return ft_fail(error_or_null, "%s is not in the job",
                 say_frame(frames, frame).words);
}

int32_t qx_frames_take_labels(qx_frames* frames, const char* labels_by_n_json,
                              size_t length, ft_err* error_or_null) {
  qx_json* labels = qx_json_parse(labels_by_n_json, length, error_or_null);
  if(labels == NULL) return -1;
  frames->label_count = 0;
  for(const qx_json* label = qx_json_is_object(labels) ? labels->first : NULL;
      label != NULL && frames->label_count < FT_MAX_FRAMES_PER_STRIP;
      label = label->next) {
    qx_frames_label* taken = &frames->labels[frames->label_count++];
    ft_text_buffer text = {taken->text, sizeof taken->text, 0};
    taken->frame = (int32_t)strtol(label->key, NULL, 10);
    qx_json_write_js_text(label, &text);
  }
  qx_json_free(labels);
  return 0;
}

static int32_t check_frame_fits(const qx_frames* frames, const ft_job* job,
                                int32_t slot,
                                int32_t number_or_minus1_for_new_frame,
                                ft_err* error_or_null) {
  const ft_job_frame* frame = &job->frames[slot];
  frame_said where = {"the new frame"};
  frame_fit fit = FIT_OK;
  int32_t other = -1;
  if(number_or_minus1_for_new_frame > 0)
    where = say_frame(frames, number_or_minus1_for_new_frame);
  if(!(frame->along_length_mm >= FRAME_MIN_ALONG_MM) ||
     !(frame->across_width_mm >= FRAME_MIN_ACROSS_MM))
    fit = FIT_TOO_SMALL;
  for(int32_t i = 0; fit == FIT_OK && i < (int32_t)job->frame_count; i++) {
    if(i == slot) continue;
    if(frames_overlap(frame, &job->frames[i])) {
      fit = FIT_OVERLAP;
      other = i;
    }
  }
  switch(fit) {
    case FIT_OK:
      return 0;
    case FIT_TOO_SMALL:
      return ft_fail(error_or_null,
                     "%s: %.1f x %.1f mm is under the minimum (%.0f x %.0f mm)",
                     where.words, frame->along_length_mm,
                     frame->across_width_mm, FRAME_MIN_ALONG_MM,
                     FRAME_MIN_ACROSS_MM);
    case FIT_OVERLAP:
      return ft_fail(
        error_or_null, "%s: it overlaps %s", where.words,
        say_frame(frames, (int32_t)job->frames[other].number).words);
  }
  return 0;
}

static bool frame_edit_fields_same(const ft_job_frame* a,
                                   const ft_job_frame* b) {
  return a->type == b->type &&
         a->is_included == b->is_included &&
         a->along_start_mm == b->along_start_mm &&
         a->across_start_mm == b->across_start_mm &&
         a->along_length_mm == b->along_length_mm &&
         a->across_width_mm == b->across_width_mm;
}

static void give_nearest_frames_ppi_and_bin(const ft_job* base,
                                            ft_job_frame* frame) {
  double at = frame->along_start_mm + frame->along_length_mm / 2;
  double best = HUGE_VAL;
  int32_t nearest = -1;
  for(int32_t i = 0; i < (int32_t)base->frame_count; i++) {
    const ft_job_frame* other = &base->frames[i];
    double centre = other->along_start_mm + other->along_length_mm / 2;
    double distance = fabs(centre - at);
    if(distance < best) {
      best = distance;
      nearest = i;
    }
  }
  if(nearest >= 0) {
    frame->output_ppi = base->frames[nearest].output_ppi;
    frame->bin_or_0_fastest = base->frames[nearest].bin_or_0_fastest;
  } else {
    frame->output_ppi = QX_FRAMES_PLANNER_DEFAULT_PPI;
    frame->bin_or_0_fastest = 0;
  }
}

static int32_t begin_edit(const qx_frames* frames, qx_frames_edit* edit,
                          ft_err* error_or_null) {
  memset(edit, 0, sizeof *edit);
  return frames->has_base ? 0 : fail_without_a_job(error_or_null);
}

static void report_number(qx_frames_edit* edit, int32_t number) {
  edit->numbers[edit->number_count++] = number;
}

static void ask_recut(qx_frames_edit* edit, int32_t number) {
  edit->recut[edit->recut_count++] = number;
}

static void ask_drop(qx_frames_edit* edit, int32_t number) {
  edit->dropped[edit->dropped_count++] = number;
}

int32_t qx_frames_plan(qx_frames* frames, const ft_lens* lens,
                       const double* target_pixels, const int* probe,
                       const int32_t* speed_over_dmax_or_null, int32_t count,
                       ft_err* error_or_null) {
  static ft_job job;
  const ft_holder* holder;
  int32_t scans;
  if(frames->has_base == false) return fail_without_a_job(error_or_null);
  if(count != (int32_t)frames->base.frame_count)
    return ft_fail(error_or_null, "plan: one size per frame of the job");
  job = frames->base;
  for(int32_t i = 0; i < count; i++) {
    job.frames[i].has_focus_probe_before_window = probe && probe[i] != 0;
    job.frames[i].prefers_speed_over_dmax =
      speed_over_dmax_or_null && speed_over_dmax_or_null[i] != 0;
  }
  holder = ft_find_holder(job.holder_type);
  if(holder == NULL) return ft_fail(error_or_null, "plan: unknown holder");
  scans = ft_plan_scans(&job, target_pixels, job.every_frame_at_strip_ppi, lens,
                        holder, error_or_null);
  if(scans < 0 || ft_validate_job(&job, lens, error_or_null)) return -1;
  frames->plan = job;
  frames->has_plan = true;
  return scans;
}

static void replan_with_the_plans_sizes(qx_frames* frames,
                                        const ft_lens* lens) {
  static double target_pixels[FT_MAX_FRAMES_PER_STRIP];
  static int probe[FT_MAX_FRAMES_PER_STRIP];
  static int32_t speed_over_dmax[FT_MAX_FRAMES_PER_STRIP];
  const ft_job* plan = &frames->plan;
  bool is_any_planned = false;
  if(frames->has_plan == false) return;
  for(int32_t i = 0; i < (int32_t)frames->base.frame_count; i++) {
    const ft_job_frame* planned = NULL;
    int32_t at = qx_frames_find_slot_or_minus1(
      plan, (int32_t)frames->base.frames[i].number);
    if(at >= 0) planned = &plan->frames[at];
    target_pixels[i] = planned != NULL &&
                           planned->is_included &&
                           planned->scan_or_0 > 0 &&
                           plan->target_long_side_pixels_or_0 > 0
                         ? ft_get_frame_target_long_side_pixels(plan, planned)
                         : 0;
    probe[i] = planned != NULL && planned->has_focus_probe_before_window;
    speed_over_dmax[i] = planned != NULL && planned->prefers_speed_over_dmax;
    is_any_planned = is_any_planned || target_pixels[i] > 0;
  }
  if(is_any_planned == false ||
     qx_frames_plan(frames, lens, target_pixels, probe, speed_over_dmax,
                    (int32_t)frames->base.frame_count, NULL) < 0)
    frames->has_plan = false;
}

static int32_t install_base(qx_frames* frames, const ft_lens* lens, ft_job* job,
                            uint32_t new_numbers_taken, ft_err* error_or_null) {
  if(ft_validate_job(job, lens, error_or_null)) return -1;
  job->next_frame_number += new_numbers_taken;
  frames->base = *job;
  replan_with_the_plans_sizes(frames, lens);
  return 0;
}

int32_t qx_frames_add_detected(qx_frames* frames,
                               const ft_stream_frame* detected,
                               const float base_transmittance[3],
                               bool has_film_base, ft_job_frame* added,
                               ft_err* error_or_null) {
  static ft_layout layout;
  static ft_job job;
  const ft_holder* holder = ft_find_holder(frames->base.holder_type);
  memset(&layout, 0, sizeof layout);
  memcpy(layout.base_transmittance, base_transmittance,
         sizeof layout.base_transmittance);
  layout.frame_count = 1;
  layout.frames[0].index = detected->index;
  layout.frames[0].type = detected->type;
  layout.frames[0].along_start_mm = detected->along_start_mm;
  layout.frames[0].along_end_mm = detected->along_end_mm;
  layout.frames[0].across_start_mm = detected->across_start_mm;
  layout.frames[0].across_end_mm = detected->across_end_mm;
  layout.frames[0].is_detection_unsure = detected->is_from_grid;
  ft_convert_layout_to_job(&layout, holder, frames->base.film,
                           QX_FRAMES_PLANNER_DEFAULT_PPI, &job);
  if(frames->base.frame_count == FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(error_or_null, "stream: too many frames");
  if(frames->base.frame_count == 0) {
    uint32_t number = frames->first_frame_number + detected->index - 1;
    if(number + 1 > frames->base.next_frame_number)
      frames->base.next_frame_number = number + 1;
    job.frames[0].number = number;
  } else {
    job.frames[0].number = frames->base.next_frame_number++;
  }
  if(frames->base.frame_count == 0 && has_film_base) {
    memcpy(frames->base.base_or_slide_black_density,
           job.base_or_slide_black_density,
           sizeof job.base_or_slide_black_density);
    frames->base.has_film_base = 1;
    frames->film_base_generation++;
  }
  frames->base.frames[frames->base.frame_count++] = job.frames[0];
  *added = job.frames[0];
  return 0;
}

static bool is_another_window(const ft_job_frame* now,
                              const ft_job_frame* said) {
  return fabs(now->along_start_mm - said->along_start_mm) > SAME_WINDOW_MM ||
         fabs(now->across_start_mm - said->across_start_mm) > SAME_WINDOW_MM ||
         fabs(now->along_length_mm - said->along_length_mm) > SAME_WINDOW_MM ||
         fabs(now->across_width_mm - said->across_width_mm) > SAME_WINDOW_MM;
}

int32_t qx_frames_take_windows(qx_frames* frames, const ft_lens* lens,
                               const char* text, size_t length,
                               qx_frames_edit* edit, ft_err* error_or_null) {
  static ft_job said;
  if(begin_edit(frames, edit, error_or_null)) return -1;
  if(ft_parse_job(&said, text, length, error_or_null)) return -1;
  for(uint32_t i = 0; i < said.frame_count; i++)
    for(uint32_t k = 0; k < frames->base.frame_count; k++) {
      ft_job_frame* frame = &frames->base.frames[k];
      if(frame->number != said.frames[i].number) continue;
      if(is_another_window(frame, &said.frames[i])) {
        frame->along_start_mm = said.frames[i].along_start_mm;
        frame->across_start_mm = said.frames[i].across_start_mm;
        frame->along_length_mm = said.frames[i].along_length_mm;
        frame->across_width_mm = said.frames[i].across_width_mm;
        ask_recut(edit, (int32_t)frame->number);
      }
    }
  if(edit->recut_count > 0) replan_with_the_plans_sizes(frames, lens);
  return edit->recut_count;
}

static bool is_partly_along_the_holder(const ft_job_frame* frame,
                                       const ft_holder* holder) {
  return holder != NULL &&
         overlap_mm(frame->along_start_mm, frame->along_length_mm, 0,
                    holder->end_mm) > 0;
}

static void move_across_onto_the_holder(ft_job_frame* frame,
                                        const ft_holder* holder) {
  bool is_wholly_off_across =
    !(overlap_mm(frame->across_start_mm, frame->across_width_mm, 0,
                 holder->width_mm) > 0);
  if(is_wholly_off_across == false) return;
  if(frame->across_start_mm < 0) frame->across_start_mm = 0;
  if(frame->across_start_mm + frame->across_width_mm > holder->width_mm)
    frame->across_start_mm = holder->width_mm - frame->across_width_mm;
}

static void cut_to_the_holder(ft_job_frame* frame, const ft_job* job) {
  const ft_holder* holder = ft_find_holder(job->holder_type);
  if(is_partly_along_the_holder(frame, holder) == false) return;
  move_across_onto_the_holder(frame, holder);
  double along_end = frame->along_start_mm + frame->along_length_mm;
  double across_end = frame->across_start_mm + frame->across_width_mm;
  if(frame->along_start_mm < 0) frame->along_start_mm = 0;
  if(frame->across_start_mm < 0) frame->across_start_mm = 0;
  if(along_end > holder->end_mm) along_end = holder->end_mm;
  if(across_end > holder->width_mm) across_end = holder->width_mm;
  frame->along_length_mm = along_end - frame->along_start_mm;
  frame->across_width_mm = across_end - frame->across_start_mm;
}

static void move_inside_the_holder(ft_job_frame* frame, const ft_job* job) {
  const ft_holder* holder = ft_find_holder(job->holder_type);
  if(is_partly_along_the_holder(frame, holder) == false) return;
  if(frame->along_start_mm < 0) frame->along_start_mm = 0;
  if(frame->across_start_mm < 0) frame->across_start_mm = 0;
  if(frame->along_start_mm + frame->along_length_mm > holder->end_mm)
    frame->along_start_mm = holder->end_mm - frame->along_length_mm;
  if(frame->across_start_mm + frame->across_width_mm > holder->width_mm)
    frame->across_start_mm = holder->width_mm - frame->across_width_mm;
  cut_to_the_holder(frame, job);
}

int32_t qx_frames_move_box(qx_frames* frames, const ft_lens* lens,
                           int32_t frame, const double* box,
                           const char* preview_meta, size_t meta_length,
                           qx_frames_edit* edit, ft_err* error_or_null) {
  static ft_job job;
  ft_axes axes;
  int32_t slot;
  if(begin_edit(frames, edit, error_or_null)) return -1;
  if(qx_frames_find_slot_or_minus1(&frames->base, frame) < 0)
    return fail_not_in_the_job(frames, frame, error_or_null);
  get_strip_preview_axes(frames, lens, preview_meta, meta_length, &axes);
  copy_base_in_strip_order(frames, &job);
  slot = qx_frames_find_slot_or_minus1(&job, frame);
  job.frames[slot].along_start_mm =
    axes.line_0_centre_along_mm + box[0] * axes.mm_per_line;
  job.frames[slot].across_start_mm =
    axes.pixel_0_centre_across_mm + box[1] * axes.mm_per_pixel;
  job.frames[slot].along_length_mm = box[2] * axes.mm_per_line;
  job.frames[slot].across_width_mm = box[3] * axes.mm_per_pixel;
  move_inside_the_holder(&job.frames[slot], &job);
  job.frames[slot].type = FT_FRAME_USER_EDITED;
  job.frames[slot].was_scanned = false;
  sort_frames_into_strip_order(&job);
  if(install_base(frames, lens, &job, 0, error_or_null)) return -1;
  ask_recut(edit, frame);
  report_number(edit, frame);
  return 0;
}

int32_t qx_frames_set(qx_frames* frames, const ft_lens* lens, const char* text,
                      size_t length, qx_frames_edit* edit,
                      ft_err* error_or_null) {
  static ft_job before, snapshot, job;
  if(begin_edit(frames, edit, error_or_null)) return -1;
  if(ft_parse_job(&snapshot, text, length, error_or_null)) return -1;
  before = frames->base;
  copy_base_in_strip_order(frames, &job);
  job.frame_count = snapshot.frame_count;
  keep_only_the_base(&snapshot);
  for(uint32_t i = 0; i < snapshot.frame_count; i++)
    job.frames[i] = snapshot.frames[i];
  if(snapshot.next_frame_number > job.next_frame_number)
    job.next_frame_number = snapshot.next_frame_number;
  sort_frames_into_strip_order(&job);
  if(install_base(frames, lens, &job, 0, error_or_null)) return -1;
  for(uint32_t i = 0; i < job.frame_count; i++) {
    int32_t at =
      qx_frames_find_slot_or_minus1(&before, (int32_t)job.frames[i].number);
    if(at < 0 ||
       frame_edit_fields_same(&before.frames[at], &job.frames[i]) == false) {
      report_number(edit, (int32_t)job.frames[i].number);
      ask_recut(edit, (int32_t)job.frames[i].number);
    }
  }
  for(uint32_t k = 0; k < before.frame_count; k++)
    if(qx_frames_find_slot_or_minus1(&job, (int32_t)before.frames[k].number) <
       0)
      ask_drop(edit, (int32_t)before.frames[k].number);
  return 0;
}

static void make_user_edited(ft_job_frame* frame) {
  frame->type = FT_FRAME_USER_EDITED;
  frame->is_detection_unsure = false;
  frame->is_included = true;
  frame->was_scanned = false;
}

int32_t qx_frames_add(qx_frames* frames, const ft_lens* lens, const double* box,
                      const char* preview_meta, size_t meta_length,
                      qx_frames_edit* edit, ft_err* error_or_null) {
  static ft_job job;
  ft_job_frame added;
  ft_axes axes;
  int32_t made;
  if(begin_edit(frames, edit, error_or_null)) return -1;
  if(frames->base.frame_count >= FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(error_or_null, "no room for another frame (64 at most)");
  get_strip_preview_axes(frames, lens, preview_meta, meta_length, &axes);
  memset(&added, 0, sizeof added);
  preview_box_to_holder_mm(&axes, box, &added);
  cut_to_the_holder(&added, &frames->base);
  make_user_edited(&added);
  give_nearest_frames_ppi_and_bin(&frames->base, &added);
  made = (int32_t)frames->base.next_frame_number;
  added.number = (uint32_t)made;
  copy_base_in_strip_order(frames, &job);
  job.frames[job.frame_count++] = added;
  sort_frames_into_strip_order(&job);
  if(check_frame_fits(frames, &job, qx_frames_find_slot_or_minus1(&job, made),
                      -1, error_or_null) ||
     install_base(frames, lens, &job, 1, error_or_null))
    return -1;
  ask_recut(edit, made);
  report_number(edit, made);
  return 0;
}

int32_t qx_frames_split(qx_frames* frames, const ft_lens* lens, int32_t frame,
                        double at, const char* preview_meta, size_t meta_length,
                        qx_frames_edit* edit, ft_err* error_or_null) {
  static ft_job job;
  ft_axes axes;
  double start_mm, at_mm, end_mm;
  int32_t slot, made;
  if(begin_edit(frames, edit, error_or_null)) return -1;
  slot = qx_frames_find_slot_or_minus1(&frames->base, frame);
  if(slot < 0) return fail_not_in_the_job(frames, frame, error_or_null);
  if(frames->base.frame_count >= FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(error_or_null, "no room for another frame (64 at most)");
  get_strip_preview_axes(frames, lens, preview_meta, meta_length, &axes);
  start_mm =
    round_to_job_text_grid_mm(frames->base.frames[slot].along_start_mm);
  at_mm = round_to_job_text_grid_mm(preview_along_to_holder_mm(&axes, at));
  end_mm = round_to_job_text_grid_mm(frames->base.frames[slot].along_start_mm +
                                     frames->base.frames[slot].along_length_mm);
  if(!(at_mm - start_mm >= FRAME_MIN_ALONG_MM) ||
     !(end_mm - at_mm >= FRAME_MIN_ALONG_MM))
    return ft_fail(error_or_null,
                   "%s: the split leaves a part under %.0f mm along",
                   say_frame(frames, frame).words, FRAME_MIN_ALONG_MM);
  copy_base_in_strip_order(frames, &job);
  slot = qx_frames_find_slot_or_minus1(&job, frame);
  made = (int32_t)job.next_frame_number;
  ft_job_frame right_part = job.frames[slot];
  right_part.number = (uint32_t)made;
  right_part.along_start_mm = at_mm;
  right_part.along_length_mm = end_mm - at_mm;
  make_user_edited(&right_part);
  job.frames[slot].along_start_mm = start_mm;
  job.frames[slot].along_length_mm = at_mm - start_mm;
  make_user_edited(&job.frames[slot]);
  job.frames[job.frame_count++] = right_part;
  sort_frames_into_strip_order(&job);
  if(check_frame_fits(frames, &job, qx_frames_find_slot_or_minus1(&job, frame),
                      frame, error_or_null) ||
     check_frame_fits(frames, &job, qx_frames_find_slot_or_minus1(&job, made),
                      made, error_or_null) ||
     install_base(frames, lens, &job, 1, error_or_null))
    return -1;
  ask_recut(edit, frame);
  ask_recut(edit, made);
  report_number(edit, frame);
  report_number(edit, made);
  return 0;
}

static ft_job_frame union_of(const ft_job_frame* first,
                             const ft_job_frame* other, int32_t number) {
  ft_job_frame unioned = *first;
  double start = first->along_start_mm;
  double end = start + first->along_length_mm;
  double across = first->across_start_mm;
  double across_end = across + first->across_width_mm;
  if(other->along_start_mm < start) start = other->along_start_mm;
  if(other->along_start_mm + other->along_length_mm > end)
    end = other->along_start_mm + other->along_length_mm;
  if(other->across_start_mm < across) across = other->across_start_mm;
  if(other->across_start_mm + other->across_width_mm > across_end)
    across_end = other->across_start_mm + other->across_width_mm;
  start = round_to_job_text_grid_mm(start);
  end = round_to_job_text_grid_mm(end);
  across = round_to_job_text_grid_mm(across);
  across_end = round_to_job_text_grid_mm(across_end);
  unioned.number = (uint32_t)number;
  unioned.along_start_mm = start;
  unioned.along_length_mm = end - start;
  unioned.across_start_mm = across;
  unioned.across_width_mm = across_end - across;
  make_user_edited(&unioned);
  return unioned;
}

static void remove_slot(ft_job* job, int32_t slot) {
  for(int32_t k = slot; k + 1 < (int32_t)job->frame_count; k++)
    job->frames[k] = job->frames[k + 1];
  job->frame_count--;
}

int32_t qx_frames_merge(qx_frames* frames, const ft_lens* lens, int32_t frame,
                        qx_frames_edit* edit, ft_err* error_or_null) {
  static ft_job job;
  int32_t slot, next, made, retired;
  ft_job_frame unioned;
  if(begin_edit(frames, edit, error_or_null)) return -1;
  if(qx_frames_find_slot_or_minus1(&frames->base, frame) < 0)
    return fail_not_in_the_job(frames, frame, error_or_null);
  copy_base_in_strip_order(frames, &job);
  slot = qx_frames_find_slot_or_minus1(&job, frame);
  next = slot + 1;
  if(next >= (int32_t)job.frame_count)
    return ft_fail(error_or_null,
                   "%s is the last frame in strip order: nothing to "
                   "merge it with",
                   say_frame(frames, frame).words);
  int32_t own = (int32_t)job.frames[slot].number;
  int32_t neighbour = (int32_t)job.frames[next].number;
  made = own < neighbour ? own : neighbour;
  retired = own < neighbour ? neighbour : own;
  unioned = union_of(&job.frames[slot], &job.frames[next], made);
  remove_slot(&job, next);
  remove_slot(&job, slot);
  job.frames[job.frame_count++] = unioned;
  sort_frames_into_strip_order(&job);
  if(check_frame_fits(frames, &job, qx_frames_find_slot_or_minus1(&job, made),
                      made, error_or_null) ||
     install_base(frames, lens, &job, 0, error_or_null))
    return -1;
  ask_drop(edit, retired);
  ask_recut(edit, made);
  report_number(edit, made);
  return 0;
}

static void shift_into_holder(ft_job_frame* frame, double along_mm,
                              double across_mm, const ft_holder* holder) {
  frame->along_start_mm += along_mm;
  frame->across_start_mm += across_mm;
  if(frame->along_start_mm < 0) frame->along_start_mm = 0;
  if(frame->across_start_mm < 0) frame->across_start_mm = 0;
  if(frame->along_start_mm + frame->along_length_mm > holder->end_mm)
    frame->along_start_mm = holder->end_mm - frame->along_length_mm;
  if(frame->across_start_mm + frame->across_width_mm > holder->width_mm)
    frame->across_start_mm = holder->width_mm - frame->across_width_mm;
}

static int32_t check_shift_made_no_new_overlap(const qx_frames* frames,
                                               const ft_job_frame* before,
                                               const ft_job_frame* after,
                                               int32_t count,
                                               ft_err* error_or_null) {
  for(int32_t i = 0; i < count; i++)
    for(int32_t k = i + 1; k < count; k++)
      if(frames_overlap(&after[i], &after[k]) &&
         frames_overlap(&before[i], &before[k]) == false)
        return ft_fail(error_or_null, "%s: it overlaps %s",
                       say_frame(frames, (int32_t)after[i].number).words,
                       say_frame(frames, (int32_t)after[k].number).words);
  return 0;
}

int32_t qx_frames_redetect(qx_frames* frames, const ft_lens* lens,
                           const char* old_text, size_t length,
                           qx_frames_edit* edit, ft_err* error_or_null) {
  static ft_job old, job;
  static ft_job_frame detected[FT_MAX_FRAMES_PER_STRIP],
    user[FT_MAX_FRAMES_PER_STRIP], user_before_shift[FT_MAX_FRAMES_PER_STRIP],
    installed[FT_MAX_FRAMES_PER_STRIP];
  static bool was_in_the_old_job[FT_MAX_FRAMES_PER_STRIP];
  static double along_shift[FT_MAX_FRAMES_PER_STRIP],
    across_shift[FT_MAX_FRAMES_PER_STRIP];
  const ft_holder* holder;
  int32_t detected_count = 0, user_count = 0, installed_count = 0;
  int32_t shifts = 0, next_number;
  int32_t status = begin_edit(frames, edit, error_or_null);
  edit->reports_shift = true;
  if(status) return -1;
  if(ft_parse_job(&old, old_text, length, error_or_null)) return -1;
  holder = ft_find_holder(frames->base.holder_type);
  if(holder == NULL) return ft_fail(error_or_null, "unknown holder");
  for(uint32_t i = 0; i < old.frame_count; i++) {
    if(old.frames[i].type == FT_FRAME_USER_EDITED)
      user[user_count++] = old.frames[i];
    else
      detected[detected_count++] = old.frames[i];
  }
  next_number =
    (int32_t)old.next_frame_number > (int32_t)frames->base.next_frame_number
      ? (int32_t)old.next_frame_number
      : (int32_t)frames->base.next_frame_number;
  for(uint32_t i = 0; i < frames->base.frame_count; i++) {
    ft_job_frame frame = frames->base.frames[i];
    double best = 0;
    int32_t at = -1;
    was_in_the_old_job[i] = false;
    for(int32_t k = 0; k < detected_count; k++) {
      double area;
      if((int32_t)detected[k].number == TAKEN_FRAME_INDEX) continue;
      area = overlap_area_mm2(&frame, &detected[k]);
      if(area > best) {
        best = area;
        at = k;
      }
    }
    if(at >= 0 && best > MATCH_MIN_AREA_FRACTION *
                           frame.along_length_mm *
                           frame.across_width_mm) {
      frame.number = detected[at].number;
      was_in_the_old_job[i] = true;
      along_shift[shifts] = frame.along_start_mm - detected[at].along_start_mm;
      across_shift[shifts] =
        frame.across_start_mm - detected[at].across_start_mm;
      shifts++;
      detected[at].number = TAKEN_FRAME_INDEX;
    } else {
      frame.number = (uint32_t)next_number++;
    }
    installed[installed_count++] = frame;
  }
  if(shifts > 0) {
    edit->shift_along_mm = median_sorting_in_place(along_shift, shifts);
    edit->shift_across_mm = median_sorting_in_place(across_shift, shifts);
    edit->has_shift = true;
  }
  for(int32_t i = 0; i < user_count; i++) {
    user_before_shift[i] = user[i];
    if(edit->has_shift)
      shift_into_holder(&user[i], edit->shift_along_mm, edit->shift_across_mm,
                        holder);
    clear_frame_plan_fields(&user[i]);
    report_number(edit, (int32_t)user[i].number);
  }
  int32_t kept_count = 0;
  for(int32_t i = 0; i < installed_count; i++) {
    bool drop = false;
    for(int32_t k = 0;
        was_in_the_old_job[i] == false && k < user_count && drop == false; k++)
      drop = frames_overlap(&installed[i], &user[k]);
    if(drop == false) installed[kept_count++] = installed[i];
  }
  installed_count = kept_count;
  if(installed_count + user_count > FT_MAX_FRAMES_PER_STRIP)
    return ft_fail(error_or_null, "re-detect: more than 64 frames");
  for(int32_t i = 0; i < user_count; i++)
    installed[installed_count++] = user[i];
  copy_base_in_strip_order(frames, &job);
  job.frame_count = (uint32_t)installed_count;
  for(int32_t i = 0; i < installed_count; i++) job.frames[i] = installed[i];
  job.next_frame_number = (uint32_t)next_number;
  sort_frames_into_strip_order(&job);
  if(check_shift_made_no_new_overlap(frames, user_before_shift, user,
                                     user_count, error_or_null))
    return -1;
  if(install_base(frames, lens, &job, 0, error_or_null)) return -1;
  edit->drops_every_preview_not_in_the_job = true;
  for(int32_t i = 0; i < installed_count; i++)
    ask_recut(edit, (int32_t)job.frames[i].number);
  return 0;
}

static int32_t append_job_text_as_json_string(qx_out* reply, const char* text,
                                              ft_err* error_or_null) {
  int32_t status = qx_out_append_format(reply, error_or_null, "\"");
  for(; *text && status == 0; text++) {
    switch(*text) {
      case '"':
      case '\\':
        status = qx_out_append_format(reply, error_or_null, "\\%c", *text);
        break;
      case '\n':
        status = qx_out_append_format(reply, error_or_null, "\\n");
        break;
      default:
        status = qx_out_append_format(reply, error_or_null, "%c", *text);
        break;
    }
  }
  return status ? status : qx_out_append_format(reply, error_or_null, "\"");
}

static void shift_key_of(const qx_frames_edit* edit,
                         char text[SHIFT_KEY_BYTES]) {
  text[0] = 0;
  if(edit->reports_shift == false) return;
  if(edit->has_shift)
    snprintf(text, SHIFT_KEY_BYTES, "\"shift\":[%.4f,%.4f],",
             edit->shift_along_mm, edit->shift_across_mm);
  else
    snprintf(text, SHIFT_KEY_BYTES, "\"shift\":null,");
}

int32_t qx_frames_edit_json(const qx_frames* frames, const qx_frames_edit* edit,
                            qx_out* reply, ft_err* error_or_null) {
  size_t length = ft_format_job(&frames->base, NULL, 0);
  char shift[SHIFT_KEY_BYTES];
  char* text;
  int32_t status;
  if(length == FT_JOB_FIELD_OUT_OF_RANGE)
    return ft_fail(error_or_null, "the job is out of range");
  text = malloc(length + 1);
  if(text == NULL) return ft_fail(error_or_null, "out of memory");
  ft_format_job(&frames->base, text, length + 1);
  shift_key_of(edit, shift);
  qx_out_clear(reply);
  status = qx_out_append_format(reply, error_or_null, "{\"n\":[");
  for(int32_t i = 0; status == 0 && i < edit->number_count; i++)
    status = qx_out_append_format(reply, error_or_null, "%s%d", i ? "," : "",
                                  (int)edit->numbers[i]);
  if(status == 0)
    status = qx_out_append_format(reply, error_or_null, "],%s\"text\":", shift);
  if(status == 0)
    status = append_job_text_as_json_string(reply, text, error_or_null);
  if(status == 0) status = qx_out_append_format(reply, error_or_null, "}");
  free(text);
  return status ? -1 : 0;
}

int32_t qx_frames_job_text(const ft_job* job, qx_out* reply,
                           ft_err* error_or_null) {
  size_t length = ft_format_job(job, NULL, 0);
  qx_out_clear(reply);
  if(qx_out_reserve_more(reply, length, NULL))
    return ft_fail(error_or_null, "out of memory");
  ft_format_job(job, (char*)reply->bytes, length + 1);
  qx_out_set_length(reply, length);
  return 0;
}

int32_t qx_frames_frame_json(const ft_job_frame* frame,
                             const ft_job* plan_or_null,
                             const ft_axes* preview_axes, const ft_lens* lens,
                             bool is_first, qx_out* reply,
                             ft_err* error_or_null) {
  const ft_job_frame* planned = NULL;
  double target_pixels = 0, depth_of_field = 0;
  for(uint32_t g = 0; plan_or_null && g < plan_or_null->frame_count; g++)
    if(plan_or_null->frames[g].number == frame->number)
      planned = &plan_or_null->frames[g];
  if(planned &&
     planned->is_included &&
     plan_or_null->target_long_side_pixels_or_0 > 0)
    target_pixels = ft_get_frame_target_long_side_pixels(plan_or_null, planned);
  const ft_holder* holder =
    plan_or_null != NULL ? ft_find_holder(plan_or_null->holder_type) : NULL;
  double scale_ceiling_ppi =
    holder != NULL ? ft_get_holder_scale_ceiling_ppi(holder) : FT_SCALE_MAX_PPI;
  if(target_pixels > 0)
    depth_of_field = ft_estimate_depth_of_field95_steps(
      lens, planned->output_ppi * ft_get_frame_bin(planned, scale_ceiling_ppi),
      ft_get_frame_bin(planned, scale_ceiling_ppi));
  return qx_out_append_format(
    reply, error_or_null,
    "%s{\"n\":%d,\"type\":\"%s\",\"low\":%s,"
    "\"x\":%.1f,\"y\":%.1f,\"w\":%.1f,\"h\":%.1f,"
    "\"px\":%g,\"ppi\":%g,\"scan\":%d,\"done\":%s,"
    "\"dof\":%.0f}",
    is_first ? "" : ",", frame->number,
    (unsigned)frame->type < FT_FRAME_TYPE_COUNT
      ? ft_frame_type_words[frame->type]
      : "full",
    frame->is_detection_unsure ? "true" : "false",
    (frame->along_start_mm - preview_axes->line_0_centre_along_mm) /
      preview_axes->mm_per_line,
    (frame->across_start_mm - preview_axes->pixel_0_centre_across_mm) /
      preview_axes->mm_per_pixel,
    frame->along_length_mm / preview_axes->mm_per_line,
    frame->across_width_mm / preview_axes->mm_per_pixel, target_pixels,
    target_pixels > 0 ? planned->output_ppi : 0,
    target_pixels > 0 ? planned->scan_or_0 : 0,
    target_pixels > 0 && planned->was_scanned ? "true" : "false",
    isfinite(depth_of_field) ? depth_of_field : 0);
}

int32_t qx_frames_job_json(const qx_frames* frames, const ft_lens* lens,
                           const char* preview_meta, size_t meta_length,
                           qx_out* reply, ft_err* error_or_null) {
  const ft_job* job = &frames->base;
  const ft_job* plan = qx_frames_plan_or_null(frames);
  int32_t scans[FT_MAX_FRAMES_PER_STRIP], scan_count = 0, status;
  ft_axes axes;
  if(frames->has_base == false) return fail_without_a_job(error_or_null);
  get_strip_preview_axes(frames, lens, preview_meta, meta_length, &axes);
  for(uint32_t i = 0;
      plan && plan->target_long_side_pixels_or_0 > 0 && i < plan->frame_count;
      i++) {
    int32_t seen;
    if(plan->frames[i].is_included == false) continue;
    for(seen = 0;
        seen < scan_count && scans[seen] != (int32_t)plan->frames[i].scan_or_0;
        seen++);
    if(seen == scan_count)
      scans[scan_count++] = (int32_t)plan->frames[i].scan_or_0;
  }
  qx_out_clear(reply);
  status =
    qx_out_append_format(reply, error_or_null, "{\"film\":\"%s\",\"holder\":",
                         job->film == FT_FILM_SLIDE ? "slide" : "neg");
  if(status == 0)
    status = qx_out_append_json_string(reply, job->holder_type, error_or_null);
  if(status == 0)
    status = qx_out_append_format(
      reply, error_or_null, ",\"windows\":%d,\"frames\":[", (int)scan_count);
  for(uint32_t i = 0; status == 0 && i < job->frame_count; i++)
    status = qx_frames_frame_json(&job->frames[i], plan, &axes, lens, i == 0,
                                  reply, error_or_null);
  return status ? status : qx_out_append_format(reply, error_or_null, "]}");
}
