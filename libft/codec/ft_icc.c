/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_icc.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"

#define SAMPLED_CURVE_ENTRIES 1024
#define HEADER_BYTES 128
#define TAG_COUNT 9
#define TAG_COUNT_BYTES 4
#define TAG_ENTRY_BYTES 12
#define TAG_DATA_AT \
  (HEADER_BYTES + TAG_COUNT_BYTES + TAG_ENTRY_BYTES * TAG_COUNT)
#define MAX_DESCRIPTION_LENGTH 63
#define MAX_SPACE_NAME_LENGTH 40
#define DESCRIPTION_SUFFIX " (flextight)"

#define HEADER_PROFILE_SIZE_AT 0
#define HEADER_VERSION_AT 8
#define HEADER_DEVICE_CLASS_AT 12
#define HEADER_COLOUR_SPACE_AT 16
#define HEADER_PCS_AT 20
#define HEADER_DATE_AT 24
#define HEADER_SIGNATURE_AT 36
#define HEADER_RENDERING_INTENT_AT 64
#define HEADER_ILLUMINANT_AT 68
#define PROFILE_VERSION_2_1 0x02100000u
#define RENDERING_INTENT_PERCEPTUAL 0
#define CREATION_YEAR 2026
#define CREATION_MONTH 1
#define CREATION_DAY 1

#define TYPE_HEADER_BYTES 8
#define DESCRIPTION_COUNT_BYTES 4
#define UNICODE_LANGUAGE_BYTES 4
#define UNICODE_COUNT_BYTES 4
#define SCRIPTCODE_CODE_BYTES 2
#define SCRIPTCODE_COUNT_BYTES 1
#define SCRIPTCODE_TEXT_BYTES 67
#define EMPTY_UNICODE_AND_SCRIPTCODE_BYTES \
  (UNICODE_LANGUAGE_BYTES +                \
   UNICODE_COUNT_BYTES +                   \
   SCRIPTCODE_CODE_BYTES +                 \
   SCRIPTCODE_COUNT_BYTES +                \
   SCRIPTCODE_TEXT_BYTES)
#define GAMMA_ONLY_CURVE_ENTRIES 1
#define ADOBE_RGB_GAMMA_563_OVER_256_U8_FIXED8 0x0233

static const double ICC_D50_ILLUMINANT[3] = {0.9642, 1.0, 0.8249};

enum {
  TAG_DESCRIPTION,
  TAG_COPYRIGHT,
  TAG_WHITE_POINT,
  TAG_RED_COLORANT,
  TAG_GREEN_COLORANT,
  TAG_BLUE_COLORANT,
  TAG_RED_CURVE,
  TAG_GREEN_CURVE,
  TAG_BLUE_CURVE
};
static const char* const TAG_SIGNATURES[TAG_COUNT] = {
  "desc", "cprt", "wtpt", "rXYZ", "gXYZ", "bXYZ", "rTRC", "gTRC", "bTRC"};

static uint32_t twos_complement_bits32(int64_t value) {
  return (uint32_t)value;
}

static void write_big_endian_s15_fixed16(uint8_t* out, double value) {
  int64_t fixed = (int64_t)floor(value * 65536.0 + 0.5);
  ft_write_big_endian32(out, 0, twos_complement_bits32(fixed));
}

static void get_xyz_from_xy(double x, double y, double xyz[3]) {
  xyz[0] = x / y;
  xyz[1] = 1;
  xyz[2] = (1 - x - y) / y;
}

static void multiply_matrix3_vector(const double matrix[9],
                                    const double vector[3], double out[3]) {
  for(uint32_t row = 0; row < 3; row++) {
    out[row] = matrix[3 * row] * vector[0] +
               matrix[3 * row + 1] * vector[1] +
               matrix[3 * row + 2] * vector[2];
  }
}

static void multiply_matrix3(const double left[9], const double right[9],
                             double out[9]) {
  for(uint32_t row = 0; row < 3; row++) {
    for(uint32_t column = 0; column < 3; column++) {
      out[3 * row + column] = 0;
      for(uint32_t index = 0; index < 3; index++) {
        out[3 * row + column] +=
          left[3 * row + index] * right[3 * index + column];
      }
    }
  }
}

void ft_get_bradford_d65_to_d50_matrix(double matrix_row_major[9]) {
  static const double BRADFORD[9] = {0.8951, 0.2664, -0.1614, -0.7502, 1.7135,
                                     0.0367, 0.0389, -0.0685, 1.0296};
  double xy[8];
  ft_get_space_primaries(FT_SPACE_SRGB, xy);
  double d65_white[3];
  get_xyz_from_xy(xy[6], xy[7], d65_white);
  double source_cone[3];
  double target_cone[3];
  multiply_matrix3_vector(BRADFORD, d65_white, source_cone);
  multiply_matrix3_vector(BRADFORD, ICC_D50_ILLUMINANT, target_cone);
  double inverse[9];
  ft_invert_matrix3(BRADFORD, inverse);
  double cone_scaled_bradford[9];
  for(uint32_t row = 0; row < 3; row++) {
    for(uint32_t column = 0; column < 3; column++) {
      cone_scaled_bradford[3 * row + column] =
        target_cone[row] / source_cone[row] * BRADFORD[3 * row + column];
    }
  }
  multiply_matrix3(inverse, cone_scaled_bradford, matrix_row_major);
}

static size_t write_ascii_only_description(uint8_t* out, const char* text) {
  size_t length_with_nul = strlen(text) + 1;
  memcpy(out, "desc", 4);
  memset(out + 4, 0, 4);
  ft_write_big_endian32(out, TYPE_HEADER_BYTES, (uint32_t)length_with_nul);
  size_t text_at = TYPE_HEADER_BYTES + DESCRIPTION_COUNT_BYTES;
  memcpy(out + text_at, text, length_with_nul);
  memset(out + text_at + length_with_nul, 0,
         EMPTY_UNICODE_AND_SCRIPTCODE_BYTES);
  return text_at + length_with_nul + EMPTY_UNICODE_AND_SCRIPTCODE_BYTES;
}

static size_t write_text(uint8_t* out, const char* text) {
  size_t length = strlen(text) + 1;
  memcpy(out, "text", 4);
  memset(out + 4, 0, 4);
  memcpy(out + 8, text, length);
  return 8 + length;
}

static size_t write_xyz(uint8_t* out, const double xyz[3]) {
  memcpy(out, "XYZ ", 4);
  memset(out + 4, 0, 4);
  write_big_endian_s15_fixed16(out + 8, xyz[0]);
  write_big_endian_s15_fixed16(out + 12, xyz[1]);
  write_big_endian_s15_fixed16(out + 16, xyz[2]);
  return 20;
}

static size_t write_curve(uint8_t* out, ft_space space) {
  memcpy(out, "curv", 4);
  memset(out + 4, 0, 4);
  if(space == FT_SPACE_ADOBE_RGB) {
    ft_write_big_endian32(out, 8, GAMMA_ONLY_CURVE_ENTRIES);
    ft_write_big_endian16(out, 12, ADOBE_RGB_GAMMA_563_OVER_256_U8_FIXED8);
    return 14;
  }
  ft_write_big_endian32(out, 8, SAMPLED_CURVE_ENTRIES);
  for(uint32_t index = 0; index < SAMPLED_CURVE_ENTRIES; index++) {
    double value =
      ft_decode_space(space, (double)index / (SAMPLED_CURVE_ENTRIES - 1));
    ft_write_big_endian16(out, 12 + 2 * index,
                          (uint32_t)floor(value * 65535 + 0.5));
  }
  return 12 + 2 * SAMPLED_CURVE_ENTRIES;
}

static void adapt_colorants_to_d50(const double rgb_to_xyz_d65[9],
                                   double colorants[3][3]) {
  double bradford[9];
  ft_get_bradford_d65_to_d50_matrix(bradford);
  for(uint32_t colorant = 0; colorant < 3; colorant++) {
    for(uint32_t row = 0; row < 3; row++) {
      colorants[colorant][row] = 0;
      for(uint32_t index = 0; index < 3; index++) {
        colorants[colorant][row] +=
          bradford[3 * row + index] * rgb_to_xyz_d65[3 * index + colorant];
      }
    }
  }
}

static size_t round_up_to_4_bytes(size_t size) {
  return (size + 3) & ~(size_t)3;
}

static size_t build_profile(const double rgb_to_xyz_d65[9], ft_space space,
                            const char* description, uint8_t* buffer,
                            size_t buffer_capacity_bytes) {
  uint8_t profile[FT_ICC_MAX_BYTES];
  if(buffer_capacity_bytes < 1) return 0;

  double colorants[3][3];
  adapt_colorants_to_d50(rgb_to_xyz_d65, colorants);

  memset(profile, 0, sizeof profile);
  size_t position = TAG_DATA_AT;
  size_t offsets[TAG_COUNT];
  size_t sizes[TAG_COUNT];
  for(uint32_t tag = 0; tag < TAG_COUNT; tag++) {
    uint8_t* out = profile + position;
    offsets[tag] = position;
    switch(tag) {
      case TAG_DESCRIPTION:
        sizes[tag] = write_ascii_only_description(out, description);
        break;
      case TAG_COPYRIGHT:
        sizes[tag] = write_text(out, "No copyright, use freely");
        break;
      case TAG_WHITE_POINT:
        sizes[tag] = write_xyz(out, ICC_D50_ILLUMINANT);
        break;
      case TAG_RED_COLORANT:
      case TAG_GREEN_COLORANT:
      case TAG_BLUE_COLORANT:
        sizes[tag] = write_xyz(out, colorants[tag - TAG_RED_COLORANT]);
        break;
      case TAG_RED_CURVE:
        sizes[tag] = write_curve(out, space);
        break;
      default:
        offsets[tag] = offsets[TAG_RED_CURVE];
        sizes[tag] = sizes[TAG_RED_CURVE];
        continue;
    }
    position += round_up_to_4_bytes(sizes[tag]);
  }

  ft_write_big_endian32(profile, HEADER_PROFILE_SIZE_AT, (uint32_t)position);
  ft_write_big_endian32(profile, HEADER_VERSION_AT, PROFILE_VERSION_2_1);
  memcpy(profile + HEADER_DEVICE_CLASS_AT, "mntr", 4);
  memcpy(profile + HEADER_COLOUR_SPACE_AT, "RGB ", 4);
  memcpy(profile + HEADER_PCS_AT, "XYZ ", 4);
  ft_write_big_endian16(profile, HEADER_DATE_AT, CREATION_YEAR);
  ft_write_big_endian16(profile, HEADER_DATE_AT + 2, CREATION_MONTH);
  ft_write_big_endian16(profile, HEADER_DATE_AT + 4, CREATION_DAY);
  memcpy(profile + HEADER_SIGNATURE_AT, "acsp", 4);
  ft_write_big_endian32(profile, HEADER_RENDERING_INTENT_AT,
                        RENDERING_INTENT_PERCEPTUAL);
  write_big_endian_s15_fixed16(profile + HEADER_ILLUMINANT_AT,
                               ICC_D50_ILLUMINANT[0]);
  write_big_endian_s15_fixed16(profile + HEADER_ILLUMINANT_AT + 4,
                               ICC_D50_ILLUMINANT[1]);
  write_big_endian_s15_fixed16(profile + HEADER_ILLUMINANT_AT + 8,
                               ICC_D50_ILLUMINANT[2]);
  ft_write_big_endian32(profile, HEADER_BYTES, TAG_COUNT);
  for(uint32_t tag = 0; tag < TAG_COUNT; tag++) {
    uint32_t entry = HEADER_BYTES + TAG_COUNT_BYTES + TAG_ENTRY_BYTES * tag;
    memcpy(profile + entry, TAG_SIGNATURES[tag], 4);
    ft_write_big_endian32(profile, entry + 4, (uint32_t)offsets[tag]);
    ft_write_big_endian32(profile, entry + 8, (uint32_t)sizes[tag]);
  }
  if(position > buffer_capacity_bytes) return 0;
  memcpy(buffer, profile, position);
  return position;
}

static void describe_profile(ft_space space,
                             char description[MAX_DESCRIPTION_LENGTH + 1]) {
  const char* suffix = DESCRIPTION_SUFFIX;
  const char* name = ft_describe_space(space);
  size_t length = 0;
  while(name[length] != '\0' && length < MAX_SPACE_NAME_LENGTH) {
    description[length] = name[length];
    length++;
  }
  for(size_t index = 0; suffix[index] != '\0'; index++) {
    description[length] = suffix[index];
    length++;
  }
  description[length] = '\0';
}

static bool is_space_known(ft_space space) {
  return (int)space >= 0 && (int)space <= FT_SPACE_REC2020;
}

size_t ft_build_icc_profile(ft_space space, uint8_t* buffer,
                            size_t buffer_capacity_bytes) {
  if(!is_space_known(space)) return 0;
  double xy[8];
  double rgb_to_xyz_d65[9];
  ft_get_space_primaries(space, xy);
  ft_compute_rgb_to_xyz(xy, rgb_to_xyz_d65);
  char description[MAX_DESCRIPTION_LENGTH + 1];
  describe_profile(space, description);
  return build_profile(rgb_to_xyz_d65, space, description, buffer,
                       buffer_capacity_bytes);
}
