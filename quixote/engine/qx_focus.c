/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_focus.h"

#include <math.h>
#include <stdarg.h>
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
#define SEARCH_REACH_STEPS 4
#define FOCUS_BAND_MAX_MM 1.0
#define SAME_BAND_PLACE_MM (FOCUS_BAND_MAX_MM / 4)
#define FOCUS_BAND_SCORED_LINES 64
#define FOCUS_BAND_EDGE_LINES 2
#define MM_PER_INCH 25.4
#define STRIP_LINE_BYTES 160
#define STRIP_VALUES_PER_FRAME 4
#define SWEEP_STATS_ONE_BYTES 48

static const char* const EDGE_VERDICT_WORDS[] = {"none", "learning", "in",
                                                 "out"};

#ifdef __GNUC__
__attribute__((format(printf, 3, 4)))
#endif
static int32_t append(qx_out* reply, ft_err* error_or_null, const char* format,
                      ...) {
  va_list arguments;
  int32_t status;
  va_start(arguments, format);
  status = qx_out_append_vprintf(reply, format, arguments, error_or_null);
  va_end(arguments);
  return status;
}

static int64_t round_offset_half_away_from_zero(double offset_steps) {
  return (int64_t)round(offset_steps);
}

static int64_t search_reach_steps(int64_t step) {
  int64_t reach = SEARCH_REACH_STEPS * step;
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

void qx_focus_sweep_reset(qx_focus* focus) { focus->sweep_count = 0; }

int32_t qx_focus_sweep_add_point(qx_focus* focus, double offset_steps,
                                 double sharpness, ft_err* error_or_null) {
  int64_t offset;
  int32_t k;
  if(!isfinite(offset_steps) || offset_steps != floor(offset_steps)) {
    return ft_fail(error_or_null, "sweep: an offset is a whole number");
  }
  offset = (int64_t)offset_steps;
  if(focus->sweep_count == QX_FOCUS_SWEEP_CROPS_MAX)
    return ft_fail(error_or_null, "sweep: too many crops");
  for(k = 0; k < focus->sweep_count; k++) {
    if(focus->sweep_offsets_ascending_steps[k] == offset)
      return ft_fail(error_or_null, "sweep: an offset twice");
  }
  for(k = focus->sweep_count;
      k > 0 && focus->sweep_offsets_ascending_steps[k - 1] > offset; k--) {
    focus->sweep_offsets_ascending_steps[k] =
      focus->sweep_offsets_ascending_steps[k - 1];
    focus->sweep_sharpness[k] = focus->sweep_sharpness[k - 1];
  }
  focus->sweep_offsets_ascending_steps[k] = offset;
  focus->sweep_sharpness[k] = sharpness;
  focus->sweep_count++;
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
           ? append(reply, error_or_null, "{\"sharp\":%.6f}", sharpness)
           : append(reply, error_or_null, "{\"sharp\":null}");
}

static void format_sweep_stats(const qx_focus* focus,
                               char stats[QX_FOCUS_LEDGER_STATS_BYTES]) {
  size_t length =
    (size_t)snprintf(stats, QX_FOCUS_LEDGER_STATS_BYTES, "sharp=");
  for(int32_t k = 0; k < focus->sweep_count; k++) {
    char one[SWEEP_STATS_ONE_BYTES];
    int written = snprintf(one, sizeof one, "%s%lld:%.4f", k ? "," : "",
                           (long long)focus->sweep_offsets_ascending_steps[k],
                           focus->sweep_sharpness[k]);
    if(written < 0 || length + (size_t)written >= QX_FOCUS_LEDGER_STATS_BYTES)
      break;
    memcpy(stats + length, one, (size_t)written + 1);
    length += (size_t)written;
  }
}

static void replay_sweep_into_search(const qx_focus* focus, const ft_lens* lens,
                                     double ppi, int32_t bin,
                                     double centre_steps, double width,
                                     double reference, int32_t lean,
                                     ft_focus_search* search) {
  double scale = ppi * bin;
  int64_t step = ft_get_share_focus_step(lens, scale, bin);
  double dof95 = ft_estimate_depth_of_field95_steps(lens, scale, bin);
  ft_begin_focus_search(search, dof95, step,
                        round_offset_half_away_from_zero(centre_steps), width,
                        reference, lean, search_reach_steps(step));
  for(int32_t k = 0; k < focus->sweep_count; k++) {
    ft_add_focus_crop(search, focus->sweep_offsets_ascending_steps[k],
                      focus->sweep_sharpness[k]);
  }
}

int32_t qx_focus_decide_search(const qx_focus* focus, const ft_lens* lens,
                               const qx_focus_search_question* question,
                               qx_focus_search_verdict* verdict_out,
                               ft_err* error_or_null) {
  ft_focus_search search;
  if(!(question->ppi > 0) ||
     question->bin < 1 ||
     !isfinite(question->centre_steps) ||
     !(question->width >= 0) ||
     !(question->reference >= 0) ||
     !(question->typical >= 0)) {
    return ft_fail(error_or_null,
                   "search: ppi, bin, centre, width, reference, typical");
  }
  if(focus->sweep_count > FT_SEARCH_CROPS_MAX)
    return ft_fail(error_or_null, "search: too many crops");
  replay_sweep_into_search(focus, lens, question->ppi, question->bin,
                           question->centre_steps, question->width,
                           question->reference, question->lean, &search);
  ft_set_focus_typical(&search, question->typical);
  ft_search_decision decision = ft_decide_focus_search(&search);
  double model = ft_get_focus_width_k(search.dof95_steps);
  memset(verdict_out, 0, sizeof *verdict_out);
  verdict_out->outcome = decision.outcome;
  verdict_out->next_crop_offset_steps = decision.next_crop_offset_steps;
  verdict_out->peak_steps = decision.focus_peak_steps;
  verdict_out->top = decision.in_focus_score_estimate;
  verdict_out->width_per_model =
    decision.bracketed_curve_k_or_0 > 0 && model > 0
      ? decision.bracketed_curve_k_or_0 / model
      : 0.0;
  verdict_out->crop_count = focus->sweep_count;
  verdict_out->why_no_focus = decision.why_no_focus;
  verdict_out->crop_spacing_steps = search.crop_spacing_steps;
  format_sweep_stats(focus, verdict_out->stats);
  return 0;
}

int32_t qx_focus_reply_search_verdict(qx_out* reply,
                                      const qx_focus_search_verdict* verdict,
                                      ft_err* error_or_null) {
  int32_t status;
  qx_out_clear(reply);
  switch(verdict->outcome) {
    case FT_SEARCH_NEXT:
      status = append(reply, error_or_null, "{\"next\":%lld,",
                      (long long)verdict->next_crop_offset_steps);
      break;
    case FT_SEARCH_DONE:
      status = append(reply, error_or_null,
                      "{\"peak\":%.1f,\"top\":%.6f,\"width\":%.3f,"
                      "\"crops\":%d,",
                      verdict->peak_steps, verdict->top,
                      verdict->width_per_model, (int)verdict->crop_count);
      break;
    case FT_SEARCH_NONE:
    default:
      status = append(reply, error_or_null, "{\"none\":");
      status = status ? status
                      : qx_out_append_json_string(
                          reply, ft_describe_search_why(verdict->why_no_focus),
                          error_or_null);
      status = status ? status
                      : append(reply, error_or_null, ",\"edge\":%d,",
                               verdict->why_no_focus == FT_SEARCH_WHY_REACH);
      break;
  }
  status = status ? status
                  : append(reply, error_or_null, "\"step\":%ld,\"stats\":",
                           (long)verdict->crop_spacing_steps);
  status = status
             ? status
             : qx_out_append_json_string(reply, verdict->stats, error_or_null);
  return status ? status : append(reply, error_or_null, "}");
}

int32_t qx_focus_check_after_scan(const qx_focus* focus, const ft_lens* lens,
                                  const qx_focus_after_question* question,
                                  qx_focus_after_verdict* verdict_out,
                                  ft_err* error_or_null) {
  ft_focus_search search;
  double peak, measured_k, top;
  if(!(question->ppi > 0) ||
     question->bin < 1 ||
     !isfinite(question->window_offset_steps)) {
    return ft_fail(error_or_null, "after: ppi, bin and the window's offset");
  }
  replay_sweep_into_search(focus, lens, question->ppi, question->bin,
                           question->window_offset_steps, 0, 0, 1, &search);
  memset(verdict_out, 0, sizeof *verdict_out);
  if(!ft_check_focus_after_scan(
       &search, round_offset_half_away_from_zero(question->window_offset_steps),
       question->window_score, &peak, &measured_k, &top)) {
    return 0;
  }
  double model = ft_get_focus_width_k(search.dof95_steps);
  double off = fabs(peak - question->window_offset_steps);
  verdict_out->has_peak = true;
  verdict_out->peak_steps = peak;
  verdict_out->top = top;
  verdict_out->width_per_model = model > 0 ? measured_k / model : 0.0;
  verdict_out->off_steps = off;
  verdict_out->dof95_steps = search.dof95_steps;
  verdict_out->is_soft = off > search.dof95_steps / 2;
  return 0;
}

int32_t qx_focus_reply_after_verdict(qx_out* reply,
                                     const qx_focus_after_verdict* verdict,
                                     ft_err* error_or_null) {
  qx_out_clear(reply);
  if(!verdict->has_peak) return append(reply, error_or_null, "{\"none\":1}");
  return append(reply, error_or_null,
                "{\"peak\":%.1f,\"top\":%.6f,\"width\":%.3f,\"off\":%.0f,"
                "\"dof\":%.1f,\"soft\":%d}",
                verdict->peak_steps, verdict->top, verdict->width_per_model,
                verdict->off_steps, verdict->dof95_steps,
                verdict->is_soft ? 1 : 0);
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
  return append(reply, error_or_null,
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
    if(!frame->is_included || frame->share_group_or_0 != question->group)
      continue;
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

static int64_t strip_deviation(const qx_focus* focus, double band_mm,
                               int32_t* lean_out) {
  const qx_focus_strip_frame* frames = focus->strip_frames;
  int32_t nearest = -1, second = -1;
  *lean_out = 1;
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
  int64_t deviation = deviation_from_current_base(focus, &frames[nearest]);
  if(second >= 0 && frames[second].band_middle_along_mm !=
                      frames[nearest].band_middle_along_mm) {
    double slope = (double)(deviation - deviation_from_current_base(
                                          focus, &frames[second])) /
                   (frames[nearest].band_middle_along_mm -
                    frames[second].band_middle_along_mm);
    double ahead = slope * (band_mm - frames[nearest].band_middle_along_mm);
    *lean_out = ahead < 0 ? -1 : 1;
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
    (verdict.has_band ? strip_deviation(focus, verdict.band_mm, &verdict.lean)
                      : 0);
  if(!verdict.has_band) return verdict;
  verdict.dof95_steps = ft_estimate_depth_of_field95_steps(
    lens, question->scale, question->request->bin_or_0_fastest);
  verdict.is_map_trusted =
    ft_can_skip_focus_crops(&focus->map, focus->holder, verdict.dof95_steps);
  return verdict;
}

qx_focus_search_start qx_focus_plan_search(
  const qx_focus* focus, const qx_focus_window_question* question,
  const qx_focus_window_verdict* verdict) {
  qx_focus_search_start start;
  ft_focus_search search;
  memset(&start, 0, sizeof start);
  start.width =
    ft_get_focusmap_width(&focus->map, focus->holder, question->bucket);
  start.typical =
    ft_get_focusmap_typical(&focus->map, focus->holder, question->bucket);
  start.reference = strip_reference_score(focus, verdict->frame,
                                          question->bucket, verdict->band_mm);
  ft_begin_focus_search(&search, verdict->dof95_steps, question->step,
                        verdict->offset_steps, start.width, start.reference,
                        verdict->lean, search_reach_steps(question->step));
  start.crop_count =
    (int32_t)ft_get_first_focus_crops(&search, start.crop_offsets_steps);
  return start;
}

static bool does_group_peek_before_its_window(const ft_job* plan,
                                              int32_t group) {
  for(uint32_t index = 0; index < plan->frame_count; index++) {
    const ft_job_frame* frame = &plan->frames[index];
    if(frame->is_included &&
       frame->share_group_or_0 == group &&
       frame->has_focus_peek_before_window)
      return true;
  }
  return false;
}

qx_focus_group_verdict qx_focus_judge_group(const qx_focus* focus,
                                            const ft_lens* lens,
                                            const qx_strip_view* strip,
                                            const ft_job* plan, int32_t group,
                                            const ft_crop_request* request,
                                            int64_t window_ppi) {
  qx_focus_group_verdict judged;
  memset(&judged.search, 0, sizeof judged.search);
  judged.scale = request->ppi * request->bin_or_0_fastest;
  judged.step =
    ft_get_share_focus_step(lens, judged.scale, request->bin_or_0_fastest);
  judged.bucket =
    ft_get_focusmap_bucket((double)window_ppi, request->bin_or_0_fastest);
  qx_focus_window_question question = {
    plan, group, request, judged.step, judged.bucket, judged.scale};
  judged.window = qx_focus_judge_window(focus, lens, strip, &question);
  bool is_peek_with_band =
    does_group_peek_before_its_window(plan, group) && judged.window.has_band;
  judged.is_sweep = is_peek_with_band && !judged.window.is_map_trusted;
  judged.is_skipped = is_peek_with_band && judged.window.is_map_trusted;
  if(judged.is_sweep)
    judged.search = qx_focus_plan_search(focus, &question, &judged.window);
  return judged;
}

int32_t qx_focus_strip_load(qx_focus* focus, const char* text, size_t length) {
  size_t at = 0;
  focus->strip_frame_count = 0;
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
    if(got != STRIP_VALUES_PER_FRAME || !isfinite(values[0])) continue;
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

int32_t qx_focus_strip_put(qx_focus* focus, int32_t frame_number,
                           double band_mm, int32_t bucket, double offset_steps,
                           double top, qx_out* reply, ft_err* error_or_null) {
  int32_t i, status;
  if(frame_number < 1 ||
     !isfinite(band_mm) ||
     bucket < 1 ||
     !isfinite(offset_steps) ||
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
  qx_out_clear(reply);
  status = append(reply, error_or_null,
                  "# focus per frame (spec 2026-11-25): band_mm bucket offset "
                  "top\n");
  for(i = 0; i < focus->strip_frame_count && status == 0; i++) {
    status = append(reply, error_or_null, "frame %d = %.3f %ld %lld %.6f\n",
                    (int)focus->strip_frames[i].frame_number,
                    focus->strip_frames[i].band_middle_along_mm,
                    (long)focus->strip_frames[i].scale_bucket,
                    (long long)focus->strip_frames[i].focus_offset_steps,
                    focus->strip_frames[i].in_focus_score);
  }
  return status;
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
  status = append(reply, error_or_null, "[");
  for(uint32_t at = 0; status == 0 && at < map->trust_count; at++) {
    const char* id = map->trusts[at].holder;
    if(previous_holder_in_sorted_records != NULL &&
       strcmp(previous_holder_in_sorted_records, id) == 0)
      continue;
    previous_holder_in_sorted_records = id;
    if(ft_find_holder(id) != NULL) continue;
    status = append(reply, error_or_null, "%s", count ? "," : "");
    status =
      status ? status : qx_out_append_json_string(reply, id, error_or_null);
    count++;
  }
  status = status ? status : append(reply, error_or_null, "]");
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
      return append(reply, error_or_null, "%s", line);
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
  status = append(reply, error_or_null, "{\"blocks\":[");
  for(; status == 0 && focus->edge_blocks_told < focus->edge_scan.count;
      focus->edge_blocks_told++, told_now++) {
    const ft_edge_block* block =
      &focus->edge_scan.blocks[focus->edge_blocks_told];
    double start_mm = block->block * FT_EDGE_BLOCK_ALONG_MM,
           end_mm = start_mm + FT_EDGE_BLOCK_ALONG_MM;
    status = append(reply, error_or_null, "%s{\"block\":%ld,\"mm\":[%g,%g],",
                    told_now ? "," : "", (long)block->block, start_mm, end_mm);
    if(status == 0 && focus->has_edge_preview_axes) {
      status =
        append(reply, error_or_null, "\"at\":[%.1f,%.1f],",
               (start_mm - axes->line_0_centre_along_mm) / axes->mm_per_line,
               (end_mm - axes->line_0_centre_along_mm) / axes->mm_per_line);
    }
    status = status
               ? status
               : append(reply, error_or_null,
                        "\"edges\":%u,\"spread\":", (unsigned)block->edges);
    if(isfinite(block->spread_um)) {
      status = status ? status
                      : append(reply, error_or_null, "%.2f", block->spread_um);
    } else {
      status = status ? status : append(reply, error_or_null, "null");
    }
    status = status ? status
                    : append(reply, error_or_null, ",\"verdict\":\"%s\"}",
                             EDGE_VERDICT_WORDS[block->verdict]);
  }
  status = status ? status : append(reply, error_or_null, "],");
  if(ft_get_edgeband_limits(history, &low, &high)) {
    status = status ? status
                    : append(reply, error_or_null,
                             "\"low\":%.2f,\"high\":%.2f,", low, high);
  } else {
    status = status
               ? status
               : append(reply, error_or_null, "\"low\":null,\"high\":null,");
  }
  return status ? status
                : append(reply, error_or_null, "\"strips\":%u}",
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
    append(reply, error_or_null, "%s", line);
  }
  stop_edge_scan(focus);
  return (int32_t)joined;
}
