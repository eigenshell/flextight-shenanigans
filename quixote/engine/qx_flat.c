/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_flat.h"

#include <stdlib.h>

#include "ft_noise_model.h"
#include "qx_meta.h"

#define RGB_CHANNELS 3

void qx_flat_read_meta(qx_flat* flat, const char* meta, size_t meta_length) {
  flat->pixels_per_line =
    qx_meta_whole_number_or_minus1(meta, meta_length, "px");
  flat->first_pixel = qx_meta_whole_number_or_minus1(meta, meta_length, "x");
  flat->bin = qx_meta_whole_number_or_minus1(meta, meta_length, "bin");
}

void qx_flat_free(qx_flat* flat) {
  free(flat->dark_line);
  free(flat->white_line);
  flat->dark_line = flat->white_line = NULL;
}

int32_t qx_flat_begin(qx_flat* flat, const uint16_t* calibration,
                      size_t calibration_lines, const char* faulty_text_or_null,
                      size_t faulty_text_length, ft_err* error_or_null) {
  ft_err split_error;
  size_t line_floats = (size_t)flat->pixels_per_line * RGB_CHANNELS;
  flat->faulty.count_per_channel[0] = flat->faulty.count_per_channel[1] =
    flat->faulty.count_per_channel[2] = 0;
  flat->dark_line = malloc(line_floats * sizeof *flat->dark_line);
  flat->white_line = malloc(line_floats * sizeof *flat->white_line);
  if(!flat->dark_line || !flat->white_line) {
    qx_flat_free(flat);
    return ft_fail(error_or_null, "out of memory");
  }
  if(ft_split_calibration(calibration, (uint32_t)calibration_lines,
                          (uint32_t)flat->pixels_per_line, flat->dark_line,
                          flat->white_line, &split_error)) {
    qx_flat_free(flat);
    return ft_fail(error_or_null, "%s", split_error.message);
  }
  if(faulty_text_or_null && flat->first_pixel >= 0)
    ft_parse_faulty_pixels(faulty_text_or_null, faulty_text_length,
                           &flat->faulty);
  return 0;
}

int32_t qx_flat_flatten_lines(const qx_flat* flat, const uint16_t* raw,
                              size_t lines, float* transmittance_out) {
  ft_apply_flat_field(raw, (uint32_t)lines, (uint32_t)flat->pixels_per_line,
                      flat->dark_line, flat->white_line, transmittance_out);
  if(!lines || !(flat->faulty.count_per_channel[0] +
                 flat->faulty.count_per_channel[1] +
                 flat->faulty.count_per_channel[2]))
    return 0;
  return ft_repair_faulty_pixels(
           transmittance_out, (uint32_t)lines, (uint32_t)flat->pixels_per_line,
           &flat->faulty, (int32_t)flat->first_pixel, (uint32_t)flat->bin)
           ? -1
           : 0;
}

int32_t qx_flat_add_defects(qx_flat* flat, const ft_defects* defects_or_null,
                            ft_err* error_or_null) {
  uint32_t i, channel;
  for(i = 0; defects_or_null && i < defects_or_null->count; i++) {
    for(channel = 0; channel < RGB_CHANNELS; channel++) {
      if(!(defects_or_null->channel_bits[i] & (1u << channel))) continue;
      if(flat->faulty.count_per_channel[channel] ==
         FT_FAULTY_PIXELS_PER_CHANNEL_MAX)
        return ft_fail(error_or_null, "too many faulty pixels in a channel");
      flat->faulty
        .ccd_pixels[channel][flat->faulty.count_per_channel[channel]++] =
        defects_or_null->ccd_pixel[i];
    }
  }
  return 0;
}

bool qx_flat_has_noise_profile(const uint16_t* calibration,
                               size_t calibration_lines,
                               int64_t pixels_per_line,
                               double variance_slope_offset_rgb[6]) {
  ft_err error;
  return ft_measure_noise_profile(
           calibration, (uint32_t)calibration_lines, (uint32_t)pixels_per_line,
           variance_slope_offset_rgb, &error) != FT_NOISE_NONE;
}
