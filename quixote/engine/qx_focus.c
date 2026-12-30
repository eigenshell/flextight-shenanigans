/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_focus.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "ft_holder.h"
#include "ft_sharpness.h"
#include "ft_stream_detect.h"

#define RAW_BYTES_PER_PIXEL 6
#define CROP_PX_MAX 20000
#define CROP_BIN_MAX 12
#define EDGE_PX_MIN 8
#define REGION_MIN_LINES_AND_COLUMNS 8
#define PROBE_REACH_STEPS 4
#define FOCUS_BAND_MAX_MM 1.0
#define SAME_BAND_PLACE_MM (FOCUS_BAND_MAX_MM / 4)
#define FOCUS_BAND_SCORED_LINES 64
#define FOCUS_BAND_EDGE_LINES 2
#define MM_PER_INCH 25.4
#define STRIP_LINE_BYTES 160
#define FILM_SHIFT_KEY "film_shift_mm ="
#define FILM_SHIFT_MAX_MM 20.0
#define STRIP_VALUES_PER_FRAME 4
#define OFFSET_STEPS_FAR_BEYOND_ANY_FOCUS 1e12

static const char* const EDGE_VERDICT_WORDS[] = {"none", "learning", "in",
                                                 "out"};

static int64_t round_offset_half_away_from_zero(double offset_steps) {
  return (int64_t)round(offset_steps);
}

static int64_t probe_reach_steps(int64_t step) {
  int64_t reach = PROBE_REACH_STEPS * step;
  return reach > FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS
           ? reach
           : FT_TANDEM_BRACKET_MAX_FROM_CURVE_STEPS;
}

static void stop_edge_scan(qx_focus* focus) {
  ft_free_edge_scan(&focus->edge_scan);
  qx_flat_free(&focus->edge_flat);
  focus->is_edge_scanning = false;
}

void qx_focus_free(qx_focus* focus) { stop_edge_scan(focus); }

void qx_focus_probe_reset(qx_focus* focus) { focus->probe_crop_count = 0; }

int32_t qx_focus_probe_add_crop(qx_focus* focus, double offset_steps,
                                double sharpness, ft_err* error_or_null) {
  int64_t offset;
  int32_t k;
  if(!isfinite(offset_steps) || offset_steps != floor(offset_steps)) {
    return ft_fail(error_or_null, "focus probe: an offset is a whole number");
  }
  offset = (int64_t)offset_steps;
  if(focus->probe_crop_count == QX_FOCUS_PROBE_CROPS_MAX)
    return ft_fail(error_or_null, "focus probe: too many crops");
  for(k = 0; k < focus->probe_crop_count; k++) {
    if(focus->probe_offsets_ascending_steps[k] == offset)
      return ft_fail(error_or_null, "focus probe: an offset twice");
  }
  for(k = focus->probe_crop_count;
      k > 0 && focus->probe_offsets_ascending_steps[k - 1] > offset; k--) {
    focus->probe_offsets_ascending_steps[k] =
      focus->probe_offsets_ascending_steps[k - 1];
    focus->probe_sharpness[k] = focus->probe_sharpness[k - 1];
  }
  focus->probe_offsets_ascending_steps[k] = offset;
  focus->probe_sharpness[k] = sharpness;
  focus->probe_crop_count++;
  return 0;
}

static int32_t measure_columns(const qx_focus_raw_scan* scan,
                               int64_t first_column, int64_t column_count,
                               size_t min_lines, double* sharpness_out,
                               ft_err* error_or_null) {
  qx_flat flat = {0};
  float *transmittance = NULL, *columns = NULL, *dark_pairs = NULL,
        *white_pairs = NULL;
  ft_err noise_error;
  int32_t status = -1;
  qx_flat_read_meta(&flat, scan->meta, scan->meta_length);
  if(flat.pixels_per_line < 1 ||
     flat.pixels_per_line > CROP_PX_MAX ||
     flat.bin < 1 ||
     flat.bin > CROP_BIN_MAX) {
    return ft_fail(error_or_null, "the scan's .txt has no px or bin");
  }
  if(scan->raw == NULL || scan->calibration == NULL)
    return ft_fail(error_or_null, "no scan or no calibration");
  size_t line_bytes = (size_t)flat.pixels_per_line * RAW_BYTES_PER_PIXEL;
  size_t lines = scan->raw_bytes / line_bytes;
  size_t calibration_lines = scan->calibration_bytes / line_bytes;
  if(calibration_lines < 1 || lines < min_lines || lines < 1) {
    return ft_fail(error_or_null, "too few lines");
  }
  if(first_column < 0 ||
     column_count < 1 ||
     first_column + column_count > flat.pixels_per_line) {
    return ft_fail(error_or_null, "columns outside the scan");
  }
  transmittance =
    malloc(lines * (size_t)flat.pixels_per_line * 3 * sizeof *transmittance);
  dark_pairs = malloc((size_t)flat.pixels_per_line * sizeof *dark_pairs);
  white_pairs = malloc((size_t)flat.pixels_per_line * sizeof *white_pairs);
  if(transmittance == NULL || dark_pairs == NULL || white_pairs == NULL) {
    ft_fail(error_or_null, "out of memory");
    goto out;
  }
  if(qx_flat_begin(&flat, scan->calibration, calibration_lines,
                   scan->faulty_text, scan->faulty_text_length, error_or_null))
    goto out;
  if(qx_flat_flatten_lines(&flat, scan->raw, lines, transmittance)) {
    ft_fail(error_or_null, "out of memory");
    goto out;
  }
  columns = transmittance;
  if(first_column > 0 || column_count < flat.pixels_per_line) {
    columns = malloc(lines * (size_t)column_count * 3 * sizeof *columns);
    if(columns == NULL) {
      ft_fail(error_or_null, "out of memory");
      goto out;
    }
    for(size_t line = 0; line < lines; line++) {
      memcpy(columns + line * (size_t)column_count * 3,
             transmittance +
               (line * (size_t)flat.pixels_per_line + (size_t)first_column) * 3,
             (size_t)column_count * 3 * sizeof *columns);
    }
  }
  lines =
    ft_align_rgb_rows(columns, (uint32_t)lines, (uint32_t)column_count,
                      (uint32_t)(FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / flat.bin));
  if(ft_measure_neighbour_difference_noise(
       scan->calibration, (uint32_t)calibration_lines,
       (uint32_t)flat.pixels_per_line, 1, flat.dark_line, flat.white_line,
       dark_pairs, white_pairs, &noise_error) != 0) {
    ft_fail(error_or_null, "%s", noise_error.message);
    goto out;
  }
  *sharpness_out = ft_measure_grain_sharpness(
    columns, (uint32_t)lines, (uint32_t)column_count, dark_pairs + first_column,
    white_pairs + first_column, NULL);
  status = 0;
out:
  if(columns != transmittance) free(columns);
  qx_flat_free(&flat);
  free(transmittance);
  free(dark_pairs);
  free(white_pairs);
  return status;
}

int32_t qx_focus_measure_region_sharpness(const qx_focus_raw_scan* scan,
                                          int64_t first_column,
                                          int64_t column_count,
                                          double* sharpness_out,
                                          ft_err* error_or_null) {
  if(column_count < REGION_MIN_LINES_AND_COLUMNS)
    return ft_fail(error_or_null, "region: outside the scan");
  return measure_columns(scan, first_column, column_count,
                         REGION_MIN_LINES_AND_COLUMNS, sharpness_out,
                         error_or_null);
}

int32_t qx_focus_measure_whole_width_sharpness(const qx_focus_raw_scan* scan,
                                               double* sharpness_out,
                                               ft_err* error_or_null) {
  qx_flat flat = {0};
  qx_flat_read_meta(&flat, scan->meta, scan->meta_length);
  return measure_columns(scan, 0, flat.pixels_per_line, 1, sharpness_out,
                         error_or_null);
}

int32_t qx_focus_reply_sharpness(qx_out* reply, double sharpness,
                                 ft_err* error_or_null) {
  qx_out_clear(reply);
  return isfinite(sharpness)
           ? qx_out_append_format(reply, error_or_null, "{\"sharp\":%.6f}",
                                  sharpness)
           : qx_out_append_format(reply, error_or_null, "{\"sharp\":null}");
}

static int64_t get_focus_step(const qx_focus* focus, const ft_lens* lens,
                              double scale, int32_t bin) {
  return focus->is_single_pass ? ft_get_single_pass_focus_step(lens, scale, bin)
                               : ft_get_scan_focus_step(lens, scale, bin);
}

static void replay_crops_into_probe(const qx_focus* focus, const ft_lens* lens,
                                    double ppi, int32_t bin,
                                    double centre_steps, double width,
                                    double reference, int32_t lean,
                                    ft_focus_probe* probe) {
  double scale = ppi * bin;
  int64_t step = get_focus_step(focus, lens, scale, bin);
  double dof95 = ft_estimate_depth_of_field95_steps(lens, scale, bin);
  int64_t centre = round_offset_half_away_from_zero(centre_steps);
  if(focus->is_single_pass) {
    ft_begin_single_pass_focus_probe(probe, dof95, step, centre, width,
                                     probe_reach_steps(step));
  } else {
    ft_begin_focus_probe(probe, dof95, step, centre, width, reference, lean,
                         probe_reach_steps(step));
  }
  for(int32_t k = 0; k < focus->probe_crop_count; k++) {
    ft_add_focus_crop(probe, focus->probe_offsets_ascending_steps[k],
                      focus->probe_sharpness[k]);
  }
}

int32_t qx_focus_judge_probe(const qx_focus* focus, const ft_lens* lens,
                             const qx_focus_probe_question* question,
                             qx_focus_probe_verdict* verdict_out,
                             ft_err* error_or_null) {
  ft_focus_probe probe;
  if(!(question->ppi > 0) ||
     question->bin < 1 ||
     !isfinite(question->centre_steps) ||
     !(question->width >= 0) ||
     !(question->reference >= 0)) {
    return ft_fail(error_or_null,
                   "focus probe: ppi, bin, centre, width, reference");
  }
  if(focus->probe_crop_count > FT_PROBE_CROPS_MAX)
    return ft_fail(error_or_null, "focus probe: too many crops");
  replay_crops_into_probe(focus, lens, question->ppi, question->bin,
                          question->centre_steps, question->width,
                          question->reference, question->lean, &probe);
  ft_focus_verdict probed = ft_judge_focus_probe(&probe);
  double model = ft_get_focus_width_k(probe.dof95_steps);
  memset(verdict_out, 0, sizeof *verdict_out);
  verdict_out->outcome = probed.outcome;
  verdict_out->next_crop_offset_steps = probed.next_crop_offset_steps;
  verdict_out->peak_steps = probed.focus_peak_steps;
  verdict_out->top = probed.in_focus_score_estimate;
  verdict_out->width_per_model = probed.bracketed_curve_k_or_0 > 0 && model > 0
                                   ? probed.bracketed_curve_k_or_0 / model
                                   : 0.0;
  verdict_out->curve_k = probed.curve_k;
  verdict_out->crop_count = focus->probe_crop_count;
  verdict_out->why_no_focus = probed.why_no_focus;
  verdict_out->crop_spacing_steps = probe.crop_spacing_steps;
  return 0;
}

int32_t qx_focus_reply_probe_verdict(qx_out* reply,
                                     const qx_focus_probe_verdict* verdict,
                                     ft_err* error_or_null) {
  int32_t status;
  qx_out_clear(reply);
  switch(verdict->outcome) {
    case FT_PROBE_NEXT:
      status = qx_out_append_format(reply, error_or_null, "{\"next\":%lld,",
                                    (long long)verdict->next_crop_offset_steps);
      break;
    case FT_PROBE_DONE:
      status = qx_out_append_format(
        reply, error_or_null,
        "{\"peak\":%.1f,\"top\":%.6f,\"width\":%.3f,"
        "\"k\":%.9g,\"crops\":%d,",
        verdict->peak_steps, verdict->top, verdict->width_per_model,
        verdict->curve_k, (int)verdict->crop_count);
      break;
    case FT_PROBE_NONE:
    default:
      status = qx_out_append_format(reply, error_or_null, "{\"none\":");
      status = status ? status
                      : qx_out_append_json_string(
                          reply, ft_describe_probe_why(verdict->why_no_focus),
                          error_or_null);
      status = status ? status
                      : qx_out_append_format(
                          reply, error_or_null, ",\"edge\":%d,",
                          verdict->why_no_focus == FT_PROBE_WHY_REACH);
      break;
  }
  return status ? status
                : qx_out_append_format(reply, error_or_null, "\"step\":%ld}",
                                       (long)verdict->crop_spacing_steps);
}

int32_t qx_focus_judge_calibration(const qx_focus* focus, const ft_lens* lens,
                                   double ppi, int32_t bin,
                                   qx_focus_calibration_verdict* verdict_out,
                                   ft_err* error_or_null) {
  int64_t median = 0;
  if(!(ppi > 0) || bin < 1)
    return ft_fail(error_or_null, "calibration: ppi and bin");
  memset(verdict_out, 0, sizeof *verdict_out);
  verdict_out->bucket = ft_get_focusmap_bucket(ppi, bin);
  verdict_out->dof95_steps =
    ft_estimate_depth_of_field95_steps(lens, verdict_out->bucket, 1);
  verdict_out->needs_calibration = ft_needs_focus_calibration(
    &focus->map, verdict_out->bucket, verdict_out->dof95_steps, &median);
  verdict_out->result_count =
    ft_get_focusmap_median(&focus->map, verdict_out->bucket, &median);
  verdict_out->median_steps = median;
  return 0;
}

int32_t qx_focus_reply_calibration_verdict(
  qx_out* reply, const qx_focus_calibration_verdict* verdict,
  ft_err* error_or_null) {
  qx_out_clear(reply);
  return qx_out_append_format(
    reply, error_or_null,
    "{\"bucket\":%ld,\"results\":%u,\"median\":%lld,"
    "\"dof95\":%.1f,\"warn\":%d}",
    (long)verdict->bucket, (unsigned)verdict->result_count,
    (long long)verdict->median_steps, verdict->dof95_steps,
    verdict->needs_calibration ? 1 : 0);
}

static double focus_band_height_mm(double ppi, int32_t bin) {
  double lines = FOCUS_BAND_SCORED_LINES +
                 FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / (bin > 0 ? bin : 1) +
                 FOCUS_BAND_EDGE_LINES;
  double mm = lines * MM_PER_INCH / ppi;
  return ppi > 0 && mm < FOCUS_BAND_MAX_MM ? mm : FOCUS_BAND_MAX_MM;
}

static bool find_focus_crop(const qx_strip_view* strip,
                            const qx_focus_window_question* question,
                            qx_focus_window_verdict* verdict) {
  const ft_job* plan = question->plan;
  const ft_crop_request* request = question->request;
  double reach_low = request->x_mm + FT_FOCUS_BAND_REACH_MARGIN_MM,
         reach_high =
           request->x_mm + request->w_mm - FT_FOCUS_BAND_REACH_MARGIN_MM;
  for(int32_t i = 0; i < (int32_t)plan->frame_count; i++) {
    const ft_job_frame* frame = &plan->frames[i];
    double low, high,
      middle = frame->along_start_mm + frame->along_length_mm / 2, score;
    if(!frame->is_included || frame->scan_or_0 != question->scan) continue;
    low =
      frame->across_start_mm > reach_low ? frame->across_start_mm : reach_low;
    high = frame->across_start_mm + frame->across_width_mm < reach_high
             ? frame->across_start_mm + frame->across_width_mm
             : reach_high;
    if(!(high - low >= FT_FOCUS_BAND_MIN_WIDTH_MM)) continue;
    if(strip->rows != NULL && strip->row_count > 0) {
      double textured =
        ft_find_focus_band(strip->rows, (int)strip->row_count,
                           strip->pixels_per_line, strip->axes, frame, &score);
      if(score > 0) middle = textured;
    }
    double height =
      focus_band_height_mm(request->ppi, request->bin_or_0_fastest);
    verdict->crop_mm[0] = low;
    verdict->crop_mm[1] = middle - height / 2;
    verdict->crop_mm[2] = high - low;
    verdict->crop_mm[3] = height;
    verdict->frame = (int32_t)frame->number;
    verdict->band_mm = middle;
    return true;
  }
  return false;
}

static int64_t deviation_from_current_base(const qx_focus* focus,
                                           const qx_focus_strip_frame* result) {
  int64_t base;
  ft_get_focusmap_base(&focus->map, focus->holder, result->scale_bucket, &base);
  return result->focus_offset_steps - base;
}

static int64_t strip_deviation(const qx_focus* focus,
                               qx_focus_window_verdict* verdict) {
  const qx_focus_strip_frame* frames = focus->strip_frames;
  double band_mm = verdict->band_mm;
  int32_t nearest = -1, second = -1;
  verdict->lean = 1;
  for(int32_t i = 0; i < focus->strip_frame_count; i++) {
    double distance = fabs(frames[i].band_middle_along_mm - band_mm);
    if(nearest < 0 ||
       distance < fabs(frames[nearest].band_middle_along_mm - band_mm)) {
      second = nearest;
      nearest = i;
    } else if(second < 0 ||
              distance < fabs(frames[second].band_middle_along_mm - band_mm)) {
      second = i;
    }
  }
  if(nearest < 0) return 0;
  verdict->offset_from_or_null = &frames[nearest];
  int64_t deviation = deviation_from_current_base(focus, &frames[nearest]);
  if(second >= 0 && frames[second].band_middle_along_mm !=
                      frames[nearest].band_middle_along_mm) {
    double slope = (double)(deviation - deviation_from_current_base(
                                          focus, &frames[second])) /
                   (frames[nearest].band_middle_along_mm -
                    frames[second].band_middle_along_mm);
    double ahead = slope * (band_mm - frames[nearest].band_middle_along_mm);
    verdict->lean = ahead < 0 ? -1 : 1;
    verdict->lean_from_or_null = &frames[second];
  }
  return deviation;
}

static double strip_reference_score(const qx_focus* focus, int32_t frame,
                                    int32_t bucket, double band_mm) {
  for(int32_t i = 0; i < focus->strip_frame_count; i++) {
    const qx_focus_strip_frame* result = &focus->strip_frames[i];
    if(result->frame_number == frame &&
       result->scale_bucket == bucket &&
       fabs(result->band_middle_along_mm - band_mm) < SAME_BAND_PLACE_MM &&
       result->in_focus_score > 0) {
      return result->in_focus_score;
    }
  }
  return 0;
}

qx_focus_window_verdict qx_focus_judge_window(
  const qx_focus* focus, const ft_lens* lens, const qx_strip_view* strip,
  const qx_focus_window_question* question) {
  qx_focus_window_verdict verdict;
  memset(&verdict, 0, sizeof verdict);
  verdict.has_band = find_focus_crop(strip, question, &verdict);
  verdict.base_source = ft_get_focusmap_base(
    &focus->map, focus->holder, question->bucket, &verdict.base_steps);
  verdict.offset_steps =
    verdict.base_steps +
    (verdict.has_band ? strip_deviation(focus, &verdict) : 0);
  if(!verdict.has_band) return verdict;
  verdict.dof95_steps = ft_estimate_depth_of_field95_steps(
    lens, question->scale, question->request->bin_or_0_fastest);
  verdict.is_map_trusted =
    ft_can_skip_focus_crops(&focus->map, focus->holder, verdict.dof95_steps);
  return verdict;
}

qx_focus_probe_start qx_focus_plan_probe(
  const qx_focus* focus, const qx_focus_window_question* question,
  const qx_focus_window_verdict* verdict) {
  qx_focus_probe_start start;
  ft_focus_probe probe;
  memset(&start, 0, sizeof start);
  start.width =
    ft_get_focusmap_width(&focus->map, focus->holder, question->bucket);
  if(focus->is_single_pass) {
    ft_begin_single_pass_focus_probe(
      &probe, verdict->dof95_steps, question->step, verdict->offset_steps,
      start.width, probe_reach_steps(question->step));
    ft_get_first_single_pass_focus_crops(&probe, start.crop_offsets_steps);
    start.crop_count = FT_PROBE_SINGLE_PASS_FIRST_CROPS;
    return start;
  }
  start.reference = strip_reference_score(focus, verdict->frame,
                                          question->bucket, verdict->band_mm);
  ft_begin_focus_probe(&probe, verdict->dof95_steps, question->step,
                       verdict->offset_steps, start.width, start.reference,
                       verdict->lean, probe_reach_steps(question->step));
  start.crop_count =
    (int32_t)ft_get_first_focus_crops(&probe, start.crop_offsets_steps);
  return start;
}

static bool does_scan_probe_before_its_window(const ft_job* plan,
                                              int32_t scan) {
  for(uint32_t index = 0; index < plan->frame_count; index++) {
    const ft_job_frame* frame = &plan->frames[index];
    if(frame->is_included &&
       frame->scan_or_0 == scan &&
       frame->has_focus_probe_before_window)
      return true;
  }
  return false;
}

qx_focus_scan_verdict qx_focus_judge_scan(const qx_focus* focus,
                                          const ft_lens* lens,
                                          const qx_strip_view* strip,
                                          const ft_job* plan, int32_t scan,
                                          const ft_crop_request* request,
                                          int64_t window_ppi) {
  qx_focus_scan_verdict judged;
  memset(&judged.probe, 0, sizeof judged.probe);
  judged.scale = request->ppi * request->bin_or_0_fastest;
  judged.step =
    get_focus_step(focus, lens, judged.scale, request->bin_or_0_fastest);
  judged.bucket =
    ft_get_focusmap_bucket((double)window_ppi, request->bin_or_0_fastest);
  qx_focus_window_question question = {
    plan, scan, request, judged.step, judged.bucket, judged.scale};
  static const qx_strip_view SCANNED_AT_THE_MIDDLE_WHATEVER_THE_TEXTURE = {0};
  judged.window = qx_focus_judge_window(
    focus, lens,
    focus->is_single_pass ? &SCANNED_AT_THE_MIDDLE_WHATEVER_THE_TEXTURE : strip,
    &question);
  if(focus->is_single_pass) judged.window.is_map_trusted = false;
  bool is_probe_with_band =
    does_scan_probe_before_its_window(plan, scan) && judged.window.has_band;
  judged.is_probe = is_probe_with_band && !judged.window.is_map_trusted;
  judged.is_skipped = is_probe_with_band && judged.window.is_map_trusted;
  if(judged.is_probe)
    judged.probe = qx_focus_plan_probe(focus, &question, &judged.window);
  return judged;
}

static bool is_offset_a_focus_can_hold(double offset_steps) {
  return offset_steps >= -OFFSET_STEPS_FAR_BEYOND_ANY_FOCUS &&
         offset_steps <= OFFSET_STEPS_FAR_BEYOND_ANY_FOCUS;
}

static bool is_strip_frame_a_focus_can_hold(
  const double values[STRIP_VALUES_PER_FRAME]) {
  return isfinite(values[0]) &&
         values[1] >= 1 &&
         values[1] <= INT32_MAX &&
         is_offset_a_focus_can_hold(values[2]) &&
         values[3] >= 0;
}

static bool is_shift_a_strip_can_have(double shift_mm) {
  return shift_mm >= -FILM_SHIFT_MAX_MM && shift_mm <= FILM_SHIFT_MAX_MM;
}

int32_t qx_focus_strip_load(qx_focus* focus, const char* text, size_t length) {
  size_t at = 0;
  focus->strip_frame_count = 0;
  focus->film_shift_mm = 0;
  while(text != NULL &&
        at < length &&
        focus->strip_frame_count < FT_MAX_FRAMES_PER_STRIP) {
    size_t end = at;
    while(end < length && text[end] != '\n') end++;
    char line[STRIP_LINE_BYTES];
    size_t line_length =
      end - at < sizeof line - 1 ? end - at : sizeof line - 1;
    memcpy(line, text + at, line_length);
    line[line_length] = 0;
    at = end + 1;
    if(strncmp(line, FILM_SHIFT_KEY, sizeof FILM_SHIFT_KEY - 1) == 0) {
      double shift_mm = strtod(line + sizeof FILM_SHIFT_KEY - 1, NULL);
      if(is_shift_a_strip_can_have(shift_mm)) focus->film_shift_mm = shift_mm;
    }
    if(strncmp(line, "frame ", 6) != 0) continue;
    char* cursor = line + 6;
    char* next;
    long frame = strtol(cursor, &next, 10);
    if(next == cursor || frame < 1) continue;
    cursor = next;
    while(*cursor == ' ') cursor++;
    if(*cursor != '=') continue;
    cursor++;
    double values[STRIP_VALUES_PER_FRAME];
    int32_t got = 0;
    for(; got < STRIP_VALUES_PER_FRAME; got++) {
      values[got] = strtod(cursor, &next);
      if(next == cursor) break;
      cursor = next;
    }
    if(frame > INT32_MAX ||
       got != STRIP_VALUES_PER_FRAME ||
       is_strip_frame_a_focus_can_hold(values) == false)
      continue;
    qx_focus_strip_frame* result =
      &focus->strip_frames[focus->strip_frame_count++];
    result->frame_number = (int32_t)frame;
    result->band_middle_along_mm = values[0];
    result->scale_bucket = (int32_t)values[1];
    result->focus_offset_steps = (int64_t)values[2];
    result->in_focus_score = values[3];
  }
  return focus->strip_frame_count;
}

static int32_t write_strip_text(const qx_focus* focus, qx_out* reply,
                                ft_err* error_or_null) {
  qx_out_clear(reply);
  int32_t status = qx_out_append_format(
    reply, error_or_null,
    "# focus per frame (spec 2026-11-25): band_mm bucket offset "
    "top\n");
  if(focus->film_shift_mm != 0 && status == 0) {
    status = qx_out_append_format(
      reply, error_or_null, FILM_SHIFT_KEY " %.3f\n", focus->film_shift_mm);
  }
  for(int32_t i = 0; i < focus->strip_frame_count && status == 0; i++) {
    status = qx_out_append_format(
      reply, error_or_null, "frame %d = %.3f %ld %lld %.6f\n",
      (int)focus->strip_frames[i].frame_number,
      focus->strip_frames[i].band_middle_along_mm,
      (long)focus->strip_frames[i].scale_bucket,
      (long long)focus->strip_frames[i].focus_offset_steps,
      focus->strip_frames[i].in_focus_score);
  }
  return status;
}

int32_t qx_focus_put_film_shift(qx_focus* focus, double shift_mm, qx_out* reply,
                                ft_err* error_or_null) {
  if(is_shift_a_strip_can_have(shift_mm) == false)
    return ft_fail(error_or_null, "film shift: %g mm", shift_mm);
  focus->film_shift_mm = shift_mm;
  return write_strip_text(focus, reply, error_or_null);
}

int32_t qx_focus_strip_put(qx_focus* focus, int32_t frame_number,
                           double band_mm, int32_t bucket, double offset_steps,
                           double top, qx_out* reply, ft_err* error_or_null) {
  int32_t i;
  if(frame_number < 1 ||
     !isfinite(band_mm) ||
     bucket < 1 ||
     is_offset_a_focus_can_hold(offset_steps) == false ||
     !(top >= 0)) {
    return ft_fail(error_or_null,
                   "strip focus: frame, band, bucket, offset, top");
  }
  for(i = 0; i < focus->strip_frame_count &&
             focus->strip_frames[i].frame_number != frame_number;
      i++) {
  }
  if(i == focus->strip_frame_count) {
    if(focus->strip_frame_count == FT_MAX_FRAMES_PER_STRIP)
      return ft_fail(error_or_null, "strip focus: full");
    focus->strip_frame_count++;
  }
  qx_focus_strip_frame* result = &focus->strip_frames[i];
  result->frame_number = frame_number;
  result->band_middle_along_mm = band_mm;
  result->scale_bucket = bucket;
  result->focus_offset_steps = round_offset_half_away_from_zero(offset_steps);
  result->in_focus_score = top;
  return write_strip_text(focus, reply, error_or_null);
}

int32_t qx_focus_map_load(qx_focus* focus, const char* text, size_t length,
                          ft_err* error_or_null) {
  ft_err parse_error;
  if(text == NULL || length == 0) {
    ft_clear_focusmap(&focus->map);
    return 0;
  }
  if(ft_parse_focusmap(&focus->map, text, length, &parse_error) !=
     FT_FOCUSMAP_OK) {
    return ft_fail(error_or_null, "%s", parse_error.message);
  }
  return (int32_t)focus->map.trust_count;
}

int32_t qx_focus_reply_unknown_holders(const qx_focus* focus, qx_out* reply,
                                       ft_err* error_or_null) {
  const ft_focusmap* map = &focus->map;
  const char* previous_holder_in_sorted_records = NULL;
  int32_t status, count = 0;
  qx_out_clear(reply);
  status = qx_out_append_format(reply, error_or_null, "[");
  for(uint32_t at = 0; status == 0 && at < map->trust_count; at++) {
    const char* id = map->trusts[at].holder;
    if(previous_holder_in_sorted_records != NULL &&
       strcmp(previous_holder_in_sorted_records, id) == 0)
      continue;
    previous_holder_in_sorted_records = id;
    if(ft_find_holder(id) != NULL) continue;
    status = qx_out_append_format(reply, error_or_null, "%s", count ? "," : "");
    status =
      status ? status : qx_out_append_json_string(reply, id, error_or_null);
    count++;
  }
  status = status ? status : qx_out_append_format(reply, error_or_null, "]");
  return status ? -1 : count;
}

int32_t qx_focus_use_holder(qx_focus* focus, const char* holder,
                            ft_err* error_or_null) {
  if(!ft_is_focusmap_holder(holder) || ft_find_holder(holder) == NULL) {
    return ft_fail(error_or_null, "focus map: not a holder type");
  }
  memcpy(focus->holder, holder, strlen(holder) + 1);
  return 0;
}

bool qx_focus_has_holder(const qx_focus* focus) {
  return focus->holder[0] != 0;
}

int32_t qx_focus_record_peak(qx_focus* focus, const qx_focus_peak_result* peak,
                             qx_out* reply, ft_err* error_or_null) {
  ft_focusmap_trust trust;
  char line[FT_FOCUSMAP_PEAKS_LINE_BYTES];
  if(!qx_focus_has_holder(focus))
    return ft_fail(error_or_null, "focus map: no holder picked");
  if(!isfinite(peak->offset_steps) ||
     !(peak->miss_steps >= 0) ||
     !(peak->width_per_model >= 0) ||
     !(peak->top >= 0) ||
     peak->crop_count < 0) {
    return ft_fail(error_or_null,
                   "focus map: offset, crops, miss, width and top");
  }
  ft_focusmap_peak record;
  record.offset_from_curve_steps =
    round_offset_half_away_from_zero(peak->offset_steps);
  record.date_yyyymmdd = (uint32_t)peak->date_yyyymmdd;
  record.crop_count = (uint32_t)peak->crop_count;
  record.miss_from_prior_steps = (uint32_t)(peak->miss_steps + 0.5);
  record.measured_k_per_model_thousandths_or_0 =
    (uint32_t)(peak->width_per_model * 1000 + 0.5);
  record.in_focus_score_millionths_or_0 = (uint32_t)(peak->top * 1e6 + 0.5);
  switch(ft_record_focusmap_peak(&focus->map, focus->holder, peak->bucket,
                                 &record, &trust)) {
    case FT_FOCUSMAP_OK:
      ft_format_focusmap_peaks(&trust, line);
      qx_out_clear(reply);
      return qx_out_append_format(reply, error_or_null, "%s", line);
    case FT_FOCUSMAP_FULL:
      return ft_fail(error_or_null, "focus map: full");
    case FT_FOCUSMAP_BAD:
      return ft_fail(error_or_null,
                     "focus map: a bad result (scale, offset, date, bounds)");
  }
  return ft_fail(error_or_null, "focus map: an unknown result");
}

int32_t qx_focus_edge_begin(qx_focus* focus, const qx_focus_edge_window* window,
                            ft_err* error_or_null) {
  const ft_focusmap_trust* trust;
  size_t calibration_lines;
  ft_err scan_error;
  stop_edge_scan(focus);
  if(!qx_focus_has_holder(focus))
    return ft_fail(error_or_null, "edge check: no holder picked");
  if(window->pixels_per_line < EDGE_PX_MIN ||
     window->pixels_per_line > CROP_PX_MAX ||
     window->ppi < 1) {
    return ft_fail(error_or_null,
                   "edge check: the window's .txt has no px or ppi");
  }
  if(window->calibration == NULL)
    return ft_fail(error_or_null, "edge check: no calibration");
  calibration_lines = window->calibration_bytes /
                      ((size_t)window->pixels_per_line * RAW_BYTES_PER_PIXEL);
  if(calibration_lines < 1)
    return ft_fail(error_or_null, "edge check: no calibration lines");
  focus->edge_flat.pixels_per_line = window->pixels_per_line;
  if(qx_flat_begin(&focus->edge_flat, window->calibration, calibration_lines,
                   NULL, 0, error_or_null)) {
    stop_edge_scan(focus);
    return -1;
  }
  trust = ft_find_focusmap_trust(&focus->map, focus->holder, window->bucket);
  if(ft_begin_edge_scan(&focus->edge_scan, (uint32_t)window->pixels_per_line,
                        (double)window->ppi, window->along_mm,
                        trust != NULL ? &trust->edges : NULL,
                        &scan_error) != 0) {
    stop_edge_scan(focus);
    return ft_fail(error_or_null, "%s", scan_error.message);
  }
  memcpy(focus->edge_holder, focus->holder, sizeof focus->edge_holder);
  focus->edge_bucket = window->bucket;
  focus->edge_blocks_told = 0;
  focus->has_edge_preview_axes = window->preview_axes_or_null != NULL;
  if(focus->has_edge_preview_axes)
    focus->edge_preview_axes = *window->preview_axes_or_null;
  focus->is_edge_scanning = true;
  return 0;
}

static int32_t reply_new_edge_blocks(qx_focus* focus, qx_out* reply,
                                     ft_err* error_or_null) {
  const ft_edgeband_history* history = &focus->edge_scan.history_copy_at_start;
  const ft_axes* axes = &focus->edge_preview_axes;
  double low, high;
  int32_t status, told_now = 0;
  qx_out_clear(reply);
  status = qx_out_append_format(reply, error_or_null, "{\"blocks\":[");
  for(; status == 0 && focus->edge_blocks_told < focus->edge_scan.count;
      focus->edge_blocks_told++, told_now++) {
    const ft_edge_block* block =
      &focus->edge_scan.blocks[focus->edge_blocks_told];
    double start_mm = block->block * FT_EDGE_BLOCK_ALONG_MM,
           end_mm = start_mm + FT_EDGE_BLOCK_ALONG_MM;
    status = qx_out_append_format(
      reply, error_or_null, "%s{\"block\":%ld,\"mm\":[%g,%g],",
      told_now ? "," : "", (long)block->block, start_mm, end_mm);
    if(status == 0 && focus->has_edge_preview_axes) {
      status = qx_out_append_format(
        reply, error_or_null, "\"at\":[%.1f,%.1f],",
        (start_mm - axes->line_0_centre_along_mm) / axes->mm_per_line,
        (end_mm - axes->line_0_centre_along_mm) / axes->mm_per_line);
    }
    status = status ? status
                    : qx_out_append_format(
                        reply, error_or_null,
                        "\"edges\":%u,\"spread\":", (unsigned)block->edges);
    if(isfinite(block->spread_um)) {
      status = status ? status
                      : qx_out_append_format(reply, error_or_null, "%.2f",
                                             block->spread_um);
    } else {
      status =
        status ? status : qx_out_append_format(reply, error_or_null, "null");
    }
    status = status ? status
                    : qx_out_append_format(reply, error_or_null,
                                           ",\"verdict\":\"%s\"}",
                                           EDGE_VERDICT_WORDS[block->verdict]);
  }
  status = status ? status : qx_out_append_format(reply, error_or_null, "],");
  if(ft_get_edgeband_limits(history, &low, &high)) {
    status = status
               ? status
               : qx_out_append_format(reply, error_or_null,
                                      "\"low\":%.2f,\"high\":%.2f,", low, high);
  } else {
    status = status ? status
                    : qx_out_append_format(reply, error_or_null,
                                           "\"low\":null,\"high\":null,");
  }
  return status ? status
                : qx_out_append_format(reply, error_or_null, "\"strips\":%u}",
                                       (unsigned)history->strip_count);
}

int32_t qx_focus_edge_add_lines(qx_focus* focus, const uint16_t* raw,
                                size_t raw_bytes, qx_out* reply,
                                ft_err* error_or_null) {
  size_t line_bytes, lines;
  float* transmittance;
  if(!focus->is_edge_scanning)
    return ft_fail(error_or_null, "edge check: not begun");
  line_bytes = (size_t)focus->edge_scan.line_pixels * RAW_BYTES_PER_PIXEL;
  lines = raw_bytes / line_bytes;
  if(raw == NULL || raw_bytes % line_bytes != 0) {
    return ft_fail(error_or_null, "edge check: not whole lines");
  }
  if(lines > 0) {
    transmittance = malloc(
      lines * (size_t)focus->edge_scan.line_pixels * 3 * sizeof *transmittance);
    if(transmittance == NULL) return ft_fail(error_or_null, "out of memory");
    qx_flat_flatten_lines(&focus->edge_flat, raw, lines, transmittance);
    ft_add_edge_lines(&focus->edge_scan, transmittance, (uint32_t)lines);
    free(transmittance);
  }
  return reply_new_edge_blocks(focus, reply, error_or_null);
}

int32_t qx_focus_edge_end(qx_focus* focus, qx_out* reply,
                          ft_err* error_or_null) {
  if(!focus->is_edge_scanning)
    return ft_fail(error_or_null, "edge check: not begun");
  ft_end_edge_scan(&focus->edge_scan);
  return reply_new_edge_blocks(focus, reply, error_or_null);
}

int32_t qx_focus_edge_join(qx_focus* focus, bool is_new_strip, qx_out* reply,
                           ft_err* error_or_null) {
  ft_focusmap_trust written;
  ft_edgeband_history history;
  const ft_focusmap_trust* trust;
  char line[FT_FOCUSMAP_LINE_BYTES];
  uint32_t joined;
  if(!focus->is_edge_scanning)
    return ft_fail(error_or_null, "edge check: not begun");
  trust =
    ft_find_focusmap_trust(&focus->map, focus->edge_holder, focus->edge_bucket);
  if(trust != NULL) {
    history = trust->edges;
  } else {
    memset(&history, 0, sizeof history);
  }
  joined = ft_join_edge_scan(&focus->edge_scan, &history, is_new_strip);
  qx_out_clear(reply);
  if(joined > 0) {
    if(ft_record_focusmap_edges(&focus->map, focus->edge_holder,
                                focus->edge_bucket, &history,
                                &written) != FT_FOCUSMAP_OK) {
      stop_edge_scan(focus);
      return ft_fail(error_or_null,
                     "focus map: the edge history not kept (full)");
    }
    ft_format_focusmap_edges(&written, line);
    qx_out_append_format(reply, error_or_null, "%s", line);
  }
  stop_edge_scan(focus);
  return (int32_t)joined;
}
