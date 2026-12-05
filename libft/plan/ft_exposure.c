/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_exposure.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_dmax_cal.h"
#include "ft_plan.h"

#define CHANNELS 3
#define CLIP_SAFE_EXPOSURE_X100_WHEN_NOTHING_PASSES_LIGHT 100000u

typedef struct channel_light {
  double span_dn;
  double sigma_dn;
  double dark_dn;
} channel_light;

static bool is_frame_inside_the_preview(const ft_preview_frame* frame) {
  return frame->rgb_transmittance != NULL &&
         frame->width > 0 &&
         frame->height > 0 &&
         frame->x < frame->pixels_per_line &&
         frame->width <= frame->pixels_per_line - frame->x &&
         frame->y < frame->lines &&
         frame->height <= frame->lines - frame->y;
}

static bool estimate_planned_light(const ft_dmax_measure* row,
                                   const ft_lens* lens,
                                   double planned_scale_ppi,
                                   channel_light light[CHANNELS]) {
  double light_relative_to_the_measured_scale =
    ft_estimate_relative_light(lens, planned_scale_ppi) /
    ft_estimate_relative_light(lens, row->optical_scale_ppi);
  if(isfinite(light_relative_to_the_measured_scale) == false ||
     light_relative_to_the_measured_scale <= 0) {
    return false;
  }
  for(int channel = 0; channel < CHANNELS; channel++) {
    double span = row->mean_white_minus_dark_dn[channel] *
                  light_relative_to_the_measured_scale;
    double adc_top_above_dark = FT_ADC_RAW_MAX - row->mean_dark_dn[channel];
    if(span > adc_top_above_dark) span = adc_top_above_dark;
    light[channel].span_dn = span;
    light[channel].sigma_dn = row->read_noise_sigma_dn[channel];
    light[channel].dark_dn = row->mean_dark_dn[channel];
    if(span <= 0 || light[channel].sigma_dn <= 0) return false;
  }
  return true;
}

static void get_pooled_means(const ft_preview_frame* frame, uint32_t block_x,
                             uint32_t block_y, double means[CHANNELS]) {
  uint32_t x_end = block_x + FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE;
  uint32_t y_end = block_y + FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE;
  if(x_end > frame->width) x_end = frame->width;
  if(y_end > frame->height) y_end = frame->height;
  double sums[CHANNELS] = {0, 0, 0};
  for(uint32_t y = block_y; y < y_end; y++) {
    size_t line_start =
      ((size_t)(frame->y + y) * frame->pixels_per_line + frame->x) * CHANNELS;
    for(uint32_t x = block_x; x < x_end; x++) {
      const float* rgb = frame->rgb_transmittance + line_start + x * CHANNELS;
      for(int channel = 0; channel < CHANNELS; channel++) {
        sums[channel] += rgb[channel];
      }
    }
  }
  double samples = (double)(x_end - block_x) * (y_end - block_y);
  for(int channel = 0; channel < CHANNELS; channel++) {
    means[channel] = sums[channel] / samples;
  }
}

static uint32_t get_clip_safe_exposure_x100(
  const channel_light light[CHANNELS],
  const double thinnest_transmittance[CHANNELS]) {
  uint32_t safe = CLIP_SAFE_EXPOSURE_X100_WHEN_NOTHING_PASSES_LIGHT;
  double adc_used =
    FT_ADC_RAW_MAX * (1.0 - FT_EXPOSURE_ADC_SHARE_KEPT_FOR_DARK_GROWTH);
  for(int channel = 0; channel < CHANNELS; channel++) {
    double brightest_dn =
      thinnest_transmittance[channel] * light[channel].span_dn;
    if(brightest_dn <= 0) continue;
    double room = (adc_used - light[channel].dark_dn) / brightest_dn;
    double room_x100 = floor(room * FT_EXPOSURE_STOCK_X100);
    if(room_x100 < 0) room_x100 = 0;
    if(room_x100 < safe) safe = (uint32_t)room_x100;
  }
  return safe;
}

int32_t ft_advise_exposure(const ft_preview_frame* frame,
                           const ft_dmax_table* measurements,
                           const ft_lens* lens, double planned_scale_ppi,
                           ft_exposure_advice* advice, ft_err* error) {
  if(frame == NULL || is_frame_inside_the_preview(frame) == false) {
    ft_fail(error, "exposure: the frame is not inside the preview");
    return -1;
  }
  if(measurements == NULL || measurements->count == 0 || lens == NULL) {
    ft_fail(error, "exposure: no light measured yet (dmax.txt)");
    return -1;
  }
  if(isfinite(planned_scale_ppi) == false || planned_scale_ppi <= 0) {
    ft_fail(error, "exposure: planned optical scale %g ppi", planned_scale_ppi);
    return -1;
  }
  const ft_dmax_measure* row =
    ft_find_nearest_dmax_measure(measurements, planned_scale_ppi);
  channel_light light[CHANNELS];
  if(estimate_planned_light(row, lens, planned_scale_ppi, light) == false) {
    ft_fail(error, "exposure: no usable light at %g ppi optics",
            planned_scale_ppi);
    return -1;
  }
  uint32_t blocks = 0;
  uint32_t blocks_below_wanted_snr[CHANNELS] = {0, 0, 0};
  double thinnest[CHANNELS] = {0, 0, 0};
  for(uint32_t y = 0; y < frame->height;
      y += FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE) {
    for(uint32_t x = 0; x < frame->width;
        x += FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE) {
      double means[CHANNELS];
      get_pooled_means(frame, x, y, means);
      blocks++;
      for(int channel = 0; channel < CHANNELS; channel++) {
        double snr =
          means[channel] * light[channel].span_dn / light[channel].sigma_dn;
        if(snr < FT_EXPOSURE_SNR_WANTED) blocks_below_wanted_snr[channel]++;
        if(means[channel] > thinnest[channel])
          thinnest[channel] = means[channel];
      }
    }
  }
  bool is_worth_it = false;
  for(int channel = 0; channel < CHANNELS; channel++) {
    advice->floor_density[channel] =
      log10(light[channel].span_dn / light[channel].sigma_dn);
    advice->share_below_wanted_snr[channel] =
      (double)blocks_below_wanted_snr[channel] / blocks;
    advice->thinnest_transmittance[channel] = thinnest[channel];
    if(advice->share_below_wanted_snr[channel] >=
       FT_EXPOSURE_SHARE_OF_FRAME_WORTH_IT) {
      is_worth_it = true;
    }
  }
  advice->clip_safe_exposure_x100 =
    get_clip_safe_exposure_x100(light, thinnest);
  uint32_t exposure = FT_EXPOSURE_STOCK_X100;
  if(is_worth_it) {
    exposure = FT_EXPOSURE_MAX_MEASURED_LINEAR_X100;
    if(advice->clip_safe_exposure_x100 < exposure) {
      exposure = advice->clip_safe_exposure_x100;
    }
    if(exposure < FT_EXPOSURE_LEAST_WORTH_THE_TIME_X100) {
      exposure = FT_EXPOSURE_STOCK_X100;
    }
  }
  advice->exposure_x100 = exposure;
  return 0;
}
