/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_exposure.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_exposure.h"
#include "ft_geom.h"
#include "ft_line_period.h"
#include "ft_plan.h"

#define UM_PER_MM 1000.0

static int64_t clamp_to(double value, int64_t high) {
  int64_t rounded = (int64_t)floor(value + 0.5);
  if(rounded < 0) return 0;
  return rounded > high ? high : rounded;
}

static bool find_preview_span(double start_mm, double length_mm,
                              double centre_0_mm, double mm_per_step,
                              int64_t steps, uint32_t* first, uint32_t* count) {
  int64_t first_step = clamp_to((start_mm - centre_0_mm) / mm_per_step, steps);
  int64_t end_step =
    clamp_to((start_mm + length_mm - centre_0_mm) / mm_per_step, steps);
  *first = (uint32_t)first_step;
  *count = (uint32_t)(end_step - first_step);
  return end_step > first_step;
}

static bool find_preview_box(const qx_strip_view* strip,
                             const ft_job_frame* frame, ft_preview_frame* box) {
  if(strip == NULL ||
     strip->rows == NULL ||
     strip->axes == NULL ||
     strip->row_count <= 0 ||
     strip->pixels_per_line <= 0 ||
     !(strip->axes->mm_per_line > 0) ||
     !(strip->axes->mm_per_pixel > 0))
    return false;
  const ft_axes* axes = strip->axes;
  box->rgb_transmittance = strip->rows;
  box->pixels_per_line = (uint32_t)strip->pixels_per_line;
  box->lines = (uint32_t)strip->row_count;
  return find_preview_span(frame->along_start_mm, frame->along_length_mm,
                           axes->line_0_centre_along_mm, axes->mm_per_line,
                           strip->row_count, &box->y, &box->height) &&
         find_preview_span(frame->across_start_mm, frame->across_width_mm,
                           axes->pixel_0_centre_across_mm, axes->mm_per_pixel,
                           strip->pixels_per_line, &box->x, &box->width);
}

static const char* const WHY_HDR_IS_NOT_USABLE_OR_NULL[] = {
  [QX_HDR_USABLE] = NULL,
  [QX_HDR_NOT_NEEDED] = "not needed, dmax above noise floor",
  [QX_HDR_NO_DMAX] = "no dmax measured at this scale",
  [QX_HDR_NO_PREVIEW] = "no preview for this frame",
  [QX_HDR_LINE_TIME_NOT_MEASURED] =
    "line time not measured at this bin and width",
  [QX_HDR_DRUM_CANNOT_SLOW] = "drum can't slow enough at this ppi"};

typedef char why_hdr_is_not_usable_covers_every_verdict
  [sizeof WHY_HDR_IS_NOT_USABLE_OR_NULL /
         sizeof WHY_HDR_IS_NOT_USABLE_OR_NULL[0] ==
       QX_HDR_VERDICT_COUNT
     ? 1
     : -1];

const char* qx_say_why_hdr_is_not_usable_or_null(qx_hdr_verdict verdict) {
  return WHY_HDR_IS_NOT_USABLE_OR_NULL[verdict];
}

static qx_hdr_verdict judge_hdr(const qx_strip_view* strip,
                                const ft_dmax_table* dmax, const ft_lens* lens,
                                const ft_job_frame* frame,
                                double planned_scale_ppi, uint32_t window_ppi,
                                ft_line_period_setting setting,
                                uint32_t* usable_exposure_x100) {
  ft_preview_frame box;
  if(find_preview_box(strip, frame, &box) == false) return QX_HDR_NO_PREVIEW;
  ft_exposure_advice frame_advice;
  ft_err error;
  if(ft_advise_exposure(&box, dmax, lens, planned_scale_ppi, &frame_advice,
                        &error) != 0)
    return QX_HDR_NO_DMAX;
  if(frame_advice.exposure_x100 <= FT_EXPOSURE_STOCK_X100)
    return QX_HDR_NOT_NEEDED;
  if(ft_is_line_period_measured(setting) == false)
    return QX_HDR_LINE_TIME_NOT_MEASURED;
  uint32_t reach = ft_find_exposure_reach_x100(window_ppi, setting);
  uint32_t exposure =
    frame_advice.exposure_x100 < reach ? frame_advice.exposure_x100 : reach;
  if(exposure < FT_EXPOSURE_LEAST_WORTH_THE_TIME_X100)
    return QX_HDR_DRUM_CANNOT_SLOW;
  *usable_exposure_x100 = exposure;
  return QX_HDR_USABLE;
}

void qx_advise_frame_exposure(const qx_strip_view* strip,
                              const ft_dmax_table* dmax, const ft_lens* lens,
                              const ft_job_frame* frame,
                              double planned_scale_ppi, uint32_t window_ppi,
                              ft_line_period_setting setting,
                              qx_frame_exposure* advice) {
  advice->exposure_x100 = FT_EXPOSURE_STOCK_X100;
  advice->verdict = judge_hdr(strip, dmax, lens, frame, planned_scale_ppi,
                              window_ppi, setting, &advice->exposure_x100);
}

int64_t qx_get_window_ppi(const ft_crop_request* request) {
  if(request->bin_or_0_fastest < 1) return 0;
  int64_t ppi = lround(request->ppi);
  int64_t ppi_max = (int64_t)(FT_SCALE_MAX_PPI / request->bin_or_0_fastest);
  return ppi > ppi_max ? ppi_max : ppi;
}

uint32_t qx_get_window_pixels_per_line(const ft_crop_request* request) {
  int64_t width_um = (int32_t)lround(request->w_mm * UM_PER_MM);
  return (uint32_t)ft_get_window_pixels_from_um(width_um,
                                                qx_get_window_ppi(request));
}

static ft_line_period_setting get_window_line_period_setting(
  const ft_crop_request* request) {
  ft_line_period_setting setting = {(uint32_t)request->bin_or_0_fastest,
                                    qx_get_window_pixels_per_line(request)};
  return setting;
}

qx_frame_exposure qx_advise_frame_in_its_window(
  const qx_strip_view* strip, const ft_dmax_table* dmax, const ft_lens* lens,
  const ft_job_frame* frame, const ft_crop_request* request) {
  qx_frame_exposure advice;
  qx_advise_frame_exposure(strip, dmax, lens, frame,
                           request->ppi * request->bin_or_0_fastest,
                           (uint32_t)qx_get_window_ppi(request),
                           get_window_line_period_setting(request), &advice);
  return advice;
}
