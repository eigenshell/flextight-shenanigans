/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_COMPANDING_H
#define FT_COMPANDING_H

#include <stdint.h>

#define FT_COMPANDING_LARGEST_14_BIT_SAMPLE 16383
#define FT_COMPANDING_CODES 256
#define FT_COMPANDING_HEADER_ENCODING_SQRT1 "sqrt1"

#define FT_SCANNER_BIN1_WHITE_CALIBRATION_FIRST_LINE 185
#define FT_COMPANDING_DARK_CALIBRATION_LINES 100
#define FT_COMPANDING_READ_NOISE_TAIL_MARGIN_DN 8
#define FT_COMPANDING_RGB_CHANNELS 3

typedef struct ft_companding_dark {
  uint16_t lowest_sample_per_channel[FT_COMPANDING_RGB_CHANNELS];
  uint32_t calibration_lines_taken;
} ft_companding_dark;

void ft_companding_dark_begin(ft_companding_dark* dark);

void ft_companding_dark_take_line(ft_companding_dark* dark,
                                  const uint8_t* rgb_samples_little_endian,
                                  uint32_t sample_count);

void ft_companding_dark_offsets(
  const ft_companding_dark* dark,
  uint16_t rgb_offsets[FT_COMPANDING_RGB_CHANNELS]);

void ft_encode_sqrt1(const uint8_t* pixel_aligned_rgb_samples_little_endian,
                     uint32_t sample_count,
                     const uint16_t rgb_offsets[FT_COMPANDING_RGB_CHANNELS],
                     uint8_t* codes_not_overlapping_samples);

const uint16_t* ft_find_decode_table(const char* header_encoding_or_null);

void ft_decode_companded(const uint8_t* codes, uint32_t sample_count,
                         const uint16_t decode_table[FT_COMPANDING_CODES],
                         const uint16_t rgb_offsets[FT_COMPANDING_RGB_CHANNELS],
                         uint8_t* rgb_samples_little_endian);

#endif
