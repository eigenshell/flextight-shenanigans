/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_companding.h"

#include <stdint.h>
#include <string.h>

#include "ft_companding_table.h"

static const uint16_t NO_SAMPLE_YET = UINT16_MAX;

static uint32_t read_little_endian_sample(const uint8_t* bytes) {
  return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8);
}

void ft_companding_dark_begin(ft_companding_dark* dark) {
  for(uint32_t channel = 0; channel < FT_COMPANDING_RGB_CHANNELS; channel++) {
    dark->lowest_sample_per_channel[channel] = NO_SAMPLE_YET;
  }
  dark->calibration_lines_taken = 0;
}

void ft_companding_dark_take_line(ft_companding_dark* dark,
                                  const uint8_t* rgb_samples_little_endian,
                                  uint32_t sample_count) {
  if(dark->calibration_lines_taken >= FT_COMPANDING_DARK_CALIBRATION_LINES) {
    return;
  }
  dark->calibration_lines_taken++;
  for(uint32_t index = 0; index < sample_count; index++) {
    uint32_t sample =
      read_little_endian_sample(rgb_samples_little_endian + 2 * index);
    uint32_t channel = index % FT_COMPANDING_RGB_CHANNELS;
    if(sample < dark->lowest_sample_per_channel[channel]) {
      dark->lowest_sample_per_channel[channel] = (uint16_t)sample;
    }
  }
}

void ft_companding_dark_offsets(
  const ft_companding_dark* dark,
  uint16_t rgb_offsets[FT_COMPANDING_RGB_CHANNELS]) {
  for(uint32_t channel = 0; channel < FT_COMPANDING_RGB_CHANNELS; channel++) {
    uint32_t lowest = dark->lowest_sample_per_channel[channel];
    if(dark->calibration_lines_taken == 0 || lowest == NO_SAMPLE_YET) {
      lowest = 0;
    }
    rgb_offsets[channel] =
      lowest > FT_COMPANDING_READ_NOISE_TAIL_MARGIN_DN
        ? (uint16_t)(lowest - FT_COMPANDING_READ_NOISE_TAIL_MARGIN_DN)
        : 0;
  }
}

void ft_encode_sqrt1(const uint8_t* pixel_aligned_rgb_samples_little_endian,
                     uint32_t sample_count,
                     const uint16_t rgb_offsets[FT_COMPANDING_RGB_CHANNELS],
                     uint8_t* codes_not_overlapping_samples) {
  for(uint32_t index = 0; index < sample_count; index++) {
    uint32_t sample = read_little_endian_sample(
      pixel_aligned_rgb_samples_little_endian + 2 * index);
    uint32_t offset = rgb_offsets[index % FT_COMPANDING_RGB_CHANNELS];
    uint32_t above = sample > offset ? sample - offset : 0;
    if(above > FT_COMPANDING_LARGEST_14_BIT_SAMPLE) {
      above = FT_COMPANDING_LARGEST_14_BIT_SAMPLE;
    }
    codes_not_overlapping_samples[index] = sqrt1_code_of_sample[above];
  }
}

void ft_decode_companded(const uint8_t* codes, uint32_t sample_count,
                         const uint16_t decode_table[FT_COMPANDING_CODES],
                         const uint16_t rgb_offsets[FT_COMPANDING_RGB_CHANNELS],
                         uint8_t* rgb_samples_little_endian) {
  for(uint32_t index = 0; index < sample_count; index++) {
    uint32_t sample =
      (uint32_t)rgb_offsets[index % FT_COMPANDING_RGB_CHANNELS] +
      decode_table[codes[index]];
    if(sample > UINT16_MAX) sample = UINT16_MAX;
    rgb_samples_little_endian[2 * index] = (uint8_t)(sample & 0xff);
    rgb_samples_little_endian[2 * index + 1] = (uint8_t)(sample >> 8);
  }
}

const uint16_t* ft_find_decode_table(const char* header_encoding_or_null) {
  if(header_encoding_or_null == NULL) return NULL;
  if(strcmp(header_encoding_or_null, FT_COMPANDING_HEADER_ENCODING_SQRT1) ==
     0) {
    return sqrt1_centre_sample_of_code;
  }
  return NULL;
}
