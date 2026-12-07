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

static bool estimate_channel_light(const ft_dmax_measure* row, int channel,
                                   double light_relative_to_the_measured_scale,
                                   channel_light* light) {
  double span = row->mean_white_minus_dark_dn[channel] *
                light_relative_to_the_measured_scale;
  double adc_top_above_dark = FT_ADC_RAW_MAX - row->mean_dark_dn[channel];
  if(span > adc_top_above_dark) span = adc_top_above_dark;
  light->span_dn = span;
  light->sigma_dn = row->read_noise_sigma_dn[channel];
  light->dark_dn = row->mean_dark_dn[channel];
  return ft_is_positive_and_finite(light_relative_to_the_measured_scale) &&
         span > 0 &&
         light->sigma_dn > 0;
}

static double get_pooled_mean(const ft_preview_frame* frame, int channel,
                              uint32_t block_x, uint32_t block_y) {
  uint32_t x_end = block_x + FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE;
  uint32_t y_end = block_y + FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE;
  if(x_end > frame->width) x_end = frame->width;
  if(y_end > frame->height) y_end = frame->height;
  double sum = 0;
  for(uint32_t y = block_y; y < y_end; y++) {
    size_t line_start =
      ((size_t)(frame->y + y) * frame->pixels_per_line + frame->x) * CHANNELS;
    for(uint32_t x = block_x; x < x_end; x++) {
      sum += frame->rgb_transmittance[line_start + x * CHANNELS + channel];
    }
  }
  double samples = (double)(x_end - block_x) * (y_end - block_y);
  return sum / samples;
}

typedef struct channel_blocks {
  uint32_t count;
  uint32_t below_wanted_snr;
  double thinnest_transmittance;
} channel_blocks;

static channel_blocks count_channel_blocks(const ft_preview_frame* frame,
                                           int channel,
                                           const channel_light* light) {
  channel_blocks blocks = {0, 0, 0};
  for(uint32_t y = 0; y < frame->height;
      y += FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE) {
    for(uint32_t x = 0; x < frame->width;
        x += FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE) {
      double mean = get_pooled_mean(frame, channel, x, y);
      blocks.count++;
      double snr = mean * light->span_dn / light->sigma_dn;
      if(snr < FT_EXPOSURE_SNR_WANTED) blocks.below_wanted_snr++;
      if(mean > blocks.thinnest_transmittance)
        blocks.thinnest_transmittance = mean;
    }
  }
  return blocks;
}

static uint32_t get_clip_safe_exposure_x100(const channel_light* light,
                                            double thinnest_transmittance) {
  double adc_used =
    FT_ADC_RAW_MAX * (1.0 - FT_EXPOSURE_ADC_SHARE_KEPT_FOR_DARK_GROWTH);
  double brightest_dn = thinnest_transmittance * light->span_dn;
  if(brightest_dn <= 0)
    return CLIP_SAFE_EXPOSURE_X100_WHEN_NOTHING_PASSES_LIGHT;
  double room = (adc_used - light->dark_dn) / brightest_dn;
  double room_x100 = floor(room * FT_EXPOSURE_STOCK_X100);
  if(room_x100 < 0) room_x100 = 0;
  if(room_x100 < CLIP_SAFE_EXPOSURE_X100_WHEN_NOTHING_PASSES_LIGHT)
    return (uint32_t)room_x100;
  return CLIP_SAFE_EXPOSURE_X100_WHEN_NOTHING_PASSES_LIGHT;
}

int32_t ft_advise_exposure(const ft_preview_frame* frame,
                           const ft_dmax_table* measurements,
                           const ft_lens* lens, double planned_scale_ppi,
                           ft_exposure_advice* advice, ft_err* error) {
  if(frame == NULL || is_frame_inside_the_preview(frame) == false) {
    return ft_fail(error, "exposure: the frame is not inside the preview");
  }
  if(measurements == NULL || measurements->count == 0 || lens == NULL) {
    return ft_fail(error, "exposure: no light measured yet (dmax.txt)");
  }
  if(ft_is_positive_and_finite(planned_scale_ppi) == false) {
    return ft_fail(error, "exposure: planned optical scale %g ppi",
                   planned_scale_ppi);
  }
  const ft_dmax_measure* row =
    ft_find_nearest_dmax_measure(measurements, planned_scale_ppi);
  double light_relative_to_the_measured_scale =
    ft_estimate_relative_light(lens, planned_scale_ppi) /
    ft_estimate_relative_light(lens, row->optical_scale_ppi);
  ft_exposure_advice found;
  found.clip_safe_exposure_x100 =
    CLIP_SAFE_EXPOSURE_X100_WHEN_NOTHING_PASSES_LIGHT;
  bool is_worth_it = false;
  for(int channel = 0; channel < CHANNELS; channel++) {
    channel_light light;
    if(estimate_channel_light(
         row, channel, light_relative_to_the_measured_scale, &light) == false) {
      return ft_fail(error, "exposure: no usable light at %g ppi optics",
                     planned_scale_ppi);
    }
    channel_blocks blocks = count_channel_blocks(frame, channel, &light);
    found.floor_density[channel] = log10(light.span_dn / light.sigma_dn);
    found.share_below_wanted_snr[channel] =
      (double)blocks.below_wanted_snr / blocks.count;
    found.thinnest_transmittance[channel] = blocks.thinnest_transmittance;
    if(found.share_below_wanted_snr[channel] >=
       FT_EXPOSURE_SHARE_OF_FRAME_WORTH_IT) {
      is_worth_it = true;
    }
    uint32_t channel_safe =
      get_clip_safe_exposure_x100(&light, blocks.thinnest_transmittance);
    if(channel_safe < found.clip_safe_exposure_x100)
      found.clip_safe_exposure_x100 = channel_safe;
  }
  uint32_t exposure = FT_EXPOSURE_STOCK_X100;
  if(is_worth_it) {
    exposure = FT_EXPOSURE_MAX_MEASURED_LINEAR_X100;
    if(found.clip_safe_exposure_x100 < exposure) {
      exposure = found.clip_safe_exposure_x100;
    }
    if(exposure < FT_EXPOSURE_LEAST_WORTH_THE_TIME_X100) {
      exposure = FT_EXPOSURE_STOCK_X100;
    }
  }
  found.exposure_x100 = exposure;
  *advice = found;
  return 0;
}
