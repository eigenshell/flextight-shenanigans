/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_focus_sweep.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ft_focus_text.h"
#include "ft_scan_request.h"
#include "ft_sharpness.h"
#include "qx_focus.h"
#include "qx_meta.h"

#define UM_PER_MM 1000.0
#define FOCUS_TXT_BYTES_MAX 2048
#define EVERY_CCD_PIXEL_BIN 1

void qx_focus_sweep_free(qx_focus_sweep* focus) {
  qx_stream_free(&focus->preview);
  focus->has_place = false;
}

int32_t qx_focus_sweep_begin(qx_focus_sweep* focus, const char* focus_txt,
                             size_t focus_txt_length,
                             const char* connected_scanner_id_or_empty,
                             ft_err* error_or_null) {
  ft_lens lens = ft_lens_default;
  if(focus_txt_length > 0 &&
     ft_parse_lens(&lens, focus_txt, focus_txt_length, error_or_null) != 0) {
    return -1;
  }
  bool is_curve_of_another_scanner =
    lens.scanner_id_or_empty[0] != '\0' &&
    connected_scanner_id_or_empty[0] != '\0' &&
    strcmp(lens.scanner_id_or_empty, connected_scanner_id_or_empty) != 0;
  focus->lens = is_curve_of_another_scanner ? ft_lens_default : lens;
  focus->scale_index = 0;
  return ft_begin_focus_sweep(&focus->sweep, &focus->lens,
                              FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[0],
                              error_or_null);
}

int32_t qx_focus_sweep_begin_preview(
  qx_focus_sweep* focus, int32_t ccd_centre_pixel, const uint16_t* calibration,
  size_t calibration_bytes, const char* faulty_text, size_t faulty_text_length,
  const char* meta, size_t meta_length, ft_film film, ft_err* error_or_null) {
  char holder_id[FT_HOLDER_ID_MAX];
  qx_focus_sweep_free(focus);
  bool has_holder =
    qx_meta_text(meta, meta_length, "holder", holder_id, sizeof holder_id);
  focus->holder = has_holder ? ft_find_holder(holder_id) : NULL;
  if(focus->holder == NULL)
    return ft_fail(error_or_null, "the preview names no known holder");
  if(ft_get_holder_scale_ceiling_ppi(focus->holder) <
     FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[FT_FOCUS_SWEEP_SCALE_COUNT - 1]) {
    return ft_fail(error_or_null,
                   "this holder is too wide for the highest resolution: use a "
                   "35 mm holder");
  }
  return qx_stream_begin(&focus->preview, ccd_centre_pixel, calibration,
                         calibration_bytes, faulty_text, faulty_text_length,
                         meta, meta_length, film, focus->holder, error_or_null);
}

static int32_t leave_frames_in_the_detector(void* taker,
                                            const ft_stream_frame* detected,
                                            const float base_transmittance[3],
                                            bool has_film_base,
                                            ft_err* error_or_null) {
  (void)taker;
  (void)detected;
  (void)base_transmittance;
  (void)has_film_base;
  (void)error_or_null;
  return 0;
}

int32_t qx_focus_sweep_feed_preview(qx_focus_sweep* focus, const uint16_t* raw,
                                    size_t raw_bytes, ft_err* error_or_null) {
  return qx_stream_feed(&focus->preview, raw, raw_bytes,
                        leave_frames_in_the_detector, NULL, error_or_null);
}

int32_t qx_focus_sweep_end_preview(qx_focus_sweep* focus,
                                   ft_err* error_or_null) {
  if(qx_stream_end(&focus->preview, leave_frames_in_the_detector, NULL,
                   error_or_null) != 0) {
    return -1;
  }
  qx_strip_view strip = qx_stream_strip_view(&focus->preview);
  const ft_stream_detector* detector = &focus->preview.detector;
  double best_score = 0;
  for(uint32_t i = 0; i < detector->frame_count; i++) {
    const ft_stream_frame* detected = &detector->frames[i];
    ft_job_frame frame = {
      .along_start_mm = detected->along_start_mm,
      .along_length_mm = detected->along_end_mm - detected->along_start_mm,
      .across_start_mm = detected->across_start_mm,
      .across_width_mm = detected->across_end_mm - detected->across_start_mm};
    double score = 0;
    double middle =
      ft_find_focus_band(strip.rows, (int)strip.row_count,
                         strip.pixels_per_line, strip.axes, &frame, &score);
    if(!(score > best_score)) continue;
    best_score = score;
    focus->band_middle_along_mm = middle;
    focus->frame_across_start_mm = detected->across_start_mm;
    focus->frame_across_end_mm = detected->across_end_mm;
  }
  focus->has_place = best_score > 0;
  qx_stream_free(&focus->preview);
  return focus->has_place
           ? 0
           : ft_fail(error_or_null, "no frame with a picture was found");
}

int32_t qx_focus_sweep_add_crop(qx_focus_sweep* focus, double offset_steps,
                                double sharpness, ft_err* error_or_null) {
  if(offset_steps != floor(offset_steps) || fabs(offset_steps) > INT32_MAX)
    return ft_fail(error_or_null, "a focus offset is a whole number");
  return ft_add_focus_sweep_crop(&focus->sweep, (int64_t)offset_steps,
                                 sharpness, error_or_null);
}

static int32_t append_box(qx_out* reply, const char* key, double x_mm,
                          double y_mm, double w_mm, double h_mm,
                          const char* more, ft_err* error_or_null) {
  return qx_out_append_format(
    reply, error_or_null,
    "\"%s\":{\"x\":%ld,\"y\":%ld,\"w\":%ld,"
    "\"h\":%ld%s},",
    key, lround(x_mm * UM_PER_MM), lround(y_mm * UM_PER_MM),
    lround(w_mm * UM_PER_MM), lround(h_mm * UM_PER_MM), more);
}

static int32_t reply_crops_to_scan(const qx_focus_sweep* focus,
                                   const ft_focus_sweep_verdict* verdict,
                                   qx_out* reply, ft_err* error_or_null) {
  double scale = FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[focus->scale_index];
  double first_mm, last_mm;
  ft_get_holder_ccd_reach_mm(focus->holder, scale, EVERY_CCD_PIXEL_BIN,
                             focus->lens.ccd_centre_pixel, &first_mm, &last_mm);
  double window_start = fmax(first_mm, 0) + FT_CROP_REACH_ROUNDING_INSET_MM;
  double window_end =
    fmin(last_mm, focus->holder->width_mm) - FT_CROP_REACH_ROUNDING_INSET_MM;
  double crop_start = fmax(focus->frame_across_start_mm,
                           window_start + FT_FOCUS_BAND_REACH_MARGIN_MM);
  double crop_end = fmin(focus->frame_across_end_mm,
                         window_end - FT_FOCUS_BAND_REACH_MARGIN_MM);
  if(!(crop_end - crop_start >= FT_FOCUS_BAND_MIN_WIDTH_MM))
    return ft_fail(error_or_null, "the frame is outside the sensor's reach");
  double height = qx_focus_band_height_mm(scale, EVERY_CCD_PIXEL_BIN);
  double crop_y = focus->band_middle_along_mm - height / 2;
  char resolution[48];
  snprintf(resolution, sizeof resolution, ",\"ppi\":%g,\"bin\":%d", scale,
           EVERY_CCD_PIXEL_BIN);
  int32_t status = qx_out_append_format(
    reply, error_or_null, "{\"scale\":%u,\"holder\":\"%s\",",
    (unsigned)focus->scale_index, focus->holder->id);
  status = status ? status
                  : append_box(reply, "window", window_start, crop_y,
                               window_end - window_start, height, resolution,
                               error_or_null);
  status = status
             ? status
             : append_box(reply, "crop", crop_start, crop_y,
                          crop_end - crop_start, height, "", error_or_null);
  status = status ? status
                  : qx_out_append_format(reply, error_or_null, "\"offsets\":[");
  for(uint32_t i = 0; i < verdict->next_count && status == 0; i++) {
    status = qx_out_append_format(reply, error_or_null, "%s%lld", i ? "," : "",
                                  (long long)verdict->next_offsets_steps[i]);
  }
  return status ? status : qx_out_append_format(reply, error_or_null, "]}");
}

static int32_t reply_focus_txt(const qx_focus_sweep* focus, qx_out* reply,
                               ft_err* error_or_null) {
  char text[FOCUS_TXT_BYTES_MAX];
  ft_lens corrected = focus->lens;
  if(ft_correct_lens(&corrected, focus->peaks_steps, error_or_null) != 0)
    return -1;
  if(ft_write_lens(&corrected, text, sizeof text) >= sizeof text)
    return ft_fail(error_or_null, "focus.txt does not fit");
  int32_t status =
    qx_out_append_format(reply, error_or_null, "{\"focus_txt\":");
  status =
    status ? status : qx_out_append_json_string(reply, text, error_or_null);
  return status ? status : qx_out_append_format(reply, error_or_null, "}");
}

int32_t qx_focus_sweep_next(qx_focus_sweep* focus, qx_out* reply,
                            ft_err* error_or_null) {
  qx_out_clear(reply);
  if(focus->has_place == false)
    return ft_fail(error_or_null, "no frame was picked to focus on");
  while(focus->scale_index < FT_FOCUS_SWEEP_SCALE_COUNT) {
    double scale = FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[focus->scale_index];
    ft_focus_sweep_verdict verdict = ft_judge_focus_sweep(&focus->sweep);
    switch(verdict.outcome) {
      case FT_FOCUS_SWEEP_MEASURE:
        return reply_crops_to_scan(focus, &verdict, reply, error_or_null);
      case FT_FOCUS_SWEEP_NO_TEXTURE:
        return ft_fail(error_or_null,
                       "no grain or detail to focus on was found at %g ppi",
                       scale);
      case FT_FOCUS_SWEEP_OUT_OF_REACH:
        return ft_fail(error_or_null,
                       "the sharpest place at %g ppi is out of the motors' "
                       "reach",
                       scale);
      case FT_FOCUS_SWEEP_FOUND:
        break;
    }
    focus->peaks_steps[focus->scale_index++] = verdict.peak_steps;
    if(focus->scale_index < FT_FOCUS_SWEEP_SCALE_COUNT &&
       ft_begin_focus_sweep(
         &focus->sweep, &focus->lens,
         FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[focus->scale_index],
         error_or_null) != 0) {
      return -1;
    }
  }
  return reply_focus_txt(focus, reply, error_or_null);
}
