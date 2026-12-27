/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_white_check.h"

#include <stddef.h>

#include "ft_noise_model.h"

#define CHANNELS 3
#define PERCENT 100

static uint32_t count_clipped_pixels(const uint16_t* calibration,
                                     uint32_t lines, uint32_t pixels,
                                     const uint8_t* line_classes,
                                     uint32_t white_count, uint32_t channel) {
  uint32_t clipped = 0;
  for(uint32_t pixel = 0; pixel < pixels; pixel++) {
    uint64_t white_sum = 0;
    for(uint32_t line = 0; line < lines; line++) {
      if(line_classes[line] != FT_CALIBRATION_WHITE) continue;
      white_sum +=
        calibration[((size_t)line * pixels + pixel) * CHANNELS + channel];
    }
    if(white_sum >= (uint64_t)FT_WHITE_CLIPPED_FROM_MEAN_DN * white_count)
      clipped++;
  }
  return clipped;
}

int32_t ft_check_white_clipped(const uint16_t* calibration_raw, uint32_t lines,
                               uint32_t pixels, bool* is_clipped,
                               ft_err* error) {
  if(lines < 1 || pixels < 1 || lines > FT_NOISE_MAX_CALIBRATION_LINES) {
    return ft_fail(error, "white check: %u calibration lines of %u pixels",
                   (unsigned)lines, (unsigned)pixels);
  }
  uint8_t line_classes[FT_NOISE_MAX_CALIBRATION_LINES];
  float scratch[FT_NOISE_MAX_CALIBRATION_LINES];
  ft_classify_calibration_lines(calibration_raw, lines, pixels, scratch,
                                line_classes);
  uint32_t white_count = 0;
  for(uint32_t line = 0; line < lines; line++) {
    if(line_classes[line] == FT_CALIBRATION_WHITE) white_count++;
  }
  if(white_count < FT_NOISE_MIN_WHITE_LINES) {
    return ft_fail(error, "white check: %u white lines (need %d)",
                   (unsigned)white_count, FT_NOISE_MIN_WHITE_LINES);
  }
  *is_clipped = false;
  for(uint32_t channel = 0; channel < CHANNELS; channel++) {
    uint32_t clipped = count_clipped_pixels(calibration_raw, lines, pixels,
                                            line_classes, white_count, channel);
    if((uint64_t)clipped * PERCENT >
       (uint64_t)pixels * FT_WHITE_CLIPPED_PIXELS_ALLOWED_PERCENT)
      *is_clipped = true;
  }
  return 0;
}
