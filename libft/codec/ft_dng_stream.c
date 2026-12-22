/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dng_stream.h"

#include <string.h>

#include "ft_endian.h"

#define TARGET_STRIP_BYTES 262144
#define MAX_CLASSIC_TIFF_FILE_BYTES 4000000000ull
#define HEADER_BYTES 8
#define ENTRY_COUNT_BYTES 2
#define ENTRY_BYTES 12
#define NEXT_IFD_OFFSET_BYTES 4
#define NO_NEXT_IFD 0
#define ALWAYS_WRITTEN_TAG_COUNT 25
#define ORIENTATION_MIN 1
#define ORIENTATION_MAX 8
enum {
  TIFF_BYTE = 1,
  TIFF_ASCII = 2,
  TIFF_SHORT = 3,
  TIFF_LONG = 4,
  TIFF_RATIONAL = 5,
  TIFF_SRATIONAL = 10,
  TIFF_DOUBLE = 12
};
enum {
  TAG_NEW_SUBFILE_TYPE = 254,
  TAG_IMAGE_WIDTH = 256,
  TAG_IMAGE_LENGTH = 257,
  TAG_BITS_PER_SAMPLE = 258,
  TAG_COMPRESSION = 259,
  TAG_PHOTOMETRIC = 262,
  TAG_IMAGE_DESCRIPTION = 270,
  TAG_MAKE = 271,
  TAG_MODEL = 272,
  TAG_STRIP_OFFSETS = 273,
  TAG_ORIENTATION = 274,
  TAG_SAMPLES_PER_PIXEL = 277,
  TAG_ROWS_PER_STRIP = 278,
  TAG_STRIP_BYTE_COUNTS = 279,
  TAG_X_RESOLUTION = 282,
  TAG_Y_RESOLUTION = 283,
  TAG_PLANAR_CONFIGURATION = 284,
  TAG_RESOLUTION_UNIT = 296,
  TAG_SOFTWARE = 305,
  TAG_DATE_TIME = 306,
  TAG_DNG_VERSION = 50706,
  TAG_DNG_BACKWARD_VERSION = 50707,
  TAG_UNIQUE_CAMERA_MODEL = 50708,
  TAG_WHITE_LEVEL = 50717,
  TAG_COLOR_MATRIX1 = 50721,
  TAG_AS_SHOT_NEUTRAL = 50728,
  TAG_CALIBRATION_ILLUMINANT1 = 50778,
  TAG_NOISE_PROFILE = 51041
};
#define SUBFILE_FULL_RESOLUTION 0
#define COMPRESSION_NONE 1
#define PHOTOMETRIC_LINEAR_RAW 34892
#define PLANAR_CONFIGURATION_CHUNKY 1
#define RESOLUTION_UNIT_INCH 2
#define CALIBRATION_ILLUMINANT_D65 21
#define SAMPLES_PER_PIXEL 3
#define SAMPLE_BITS 16
#define WHITE_LEVEL 65535
static const int32_t SRGB_FROM_XYZ_TIMES_DENOMINATOR[9] = {
  32404542, -15371385, -4985314, -9692660, 18760108,
  415560,   556434,    -2040259, 10572252};
#define COLOR_DENOMINATOR 10000000
#define RESOLUTION_DENOMINATOR 1000

typedef struct builder {
  ft_dng_stream* dng;
  uint32_t next_entry_index, entry_count, next_value_at;
  bool is_value_area_full;
  uint32_t strip_offsets_entry_index, strip_byte_counts_entry_index;
} builder;

static uint8_t* entry_at(builder* b, uint32_t index) {
  return b->dng->fixed_header +
         HEADER_BYTES +
         ENTRY_COUNT_BYTES +
         ENTRY_BYTES * index;
}

static uint32_t round_up_to_word(uint32_t length_bytes) {
  return (length_bytes + 1) & ~1u;
}

static void add(builder* b, uint16_t tag, uint16_t type, uint32_t count,
                const uint8_t* bytes, uint32_t length) {
  uint8_t* e = entry_at(b, b->next_entry_index);
  ft_write_little_endian16(e, tag);
  ft_write_little_endian16(e + 2, type);
  ft_write_little_endian32(e + 4, count);
  memset(e + 8, 0, 4);
  if(length <= 4) {
    memcpy(e + 8, bytes, length);
  } else if(b->next_value_at + length + 1 > FT_DNG_STREAM_FIXED_MAX) {
    b->is_value_area_full = true;
  } else {
    ft_write_little_endian32(e + 8, b->next_value_at);
    memcpy(b->dng->fixed_header + b->next_value_at, bytes, length);
    b->next_value_at += round_up_to_word(length);
  }
  b->next_entry_index++;
}

static void add_short(builder* b, uint16_t tag, uint16_t value) {
  uint8_t bytes[2];
  ft_write_little_endian16(bytes, value);
  add(b, tag, TIFF_SHORT, 1, bytes, 2);
}

static void add_long(builder* b, uint16_t tag, uint32_t value) {
  uint8_t bytes[4];
  ft_write_little_endian32(bytes, value);
  add(b, tag, TIFF_LONG, 1, bytes, 4);
}

static void add_text(builder* b, uint16_t tag, const char* text) {
  uint32_t length = (uint32_t)strlen(text) + 1;
  add(b, tag, TIFF_ASCII, length, (const uint8_t*)text, length);
}

static void write_little_endian_double(uint8_t* bytes, double value) {
  uint64_t bits;
  memcpy(&bits, &value, sizeof bits);
  ft_write_little_endian32(bytes, (uint32_t)bits);
  ft_write_little_endian32(bytes + 4, (uint32_t)(bits >> 32));
}

static void add_rational(builder* b, uint16_t tag, uint32_t numerator,
                         uint32_t denominator) {
  uint8_t bytes[8];
  ft_write_little_endian32(bytes, numerator);
  ft_write_little_endian32(bytes + 4, denominator);
  add(b, tag, TIFF_RATIONAL, 1, bytes, 8);
}

static uint32_t resolution_denominator_that_fits(double ppi) {
  return ppi <= UINT32_MAX / RESOLUTION_DENOMINATOR ? RESOLUTION_DENOMINATOR
                                                    : 1;
}

int32_t ft_dng_stream_init(ft_dng_stream* dng, const ft_dng_stream_info* info,
                           ft_err* error) {
  memset(dng, 0, sizeof *dng);
  if(info->width == 0 || info->height == 0) {
    ft_fail(error, "dng: empty image");
    return -1;
  }
  uint64_t row_bytes = (uint64_t)info->width * FT_DNG_STREAM_PIXEL_BYTES;
  if(row_bytes * info->height + 65536 > MAX_CLASSIC_TIFF_FILE_BYTES) {
    ft_fail(error, "dng: %u x %u is over 4 GB", (unsigned)info->width,
            (unsigned)info->height);
    return -1;
  }
  if(strlen(info->description_or_empty) >= FT_DNG_STREAM_DESCRIPTION_MAX) {
    ft_fail(error, "dng: description too long");
    return -1;
  }
  if(info->orientation < ORIENTATION_MIN ||
     info->orientation > ORIENTATION_MAX) {
    return ft_fail(error, "dng: orientation %u", (unsigned)info->orientation);
  }
  dng->row_bytes = (uint32_t)row_bytes;
  dng->height = info->height;
  dng->rows_per_strip = TARGET_STRIP_BYTES / dng->row_bytes;
  if(dng->rows_per_strip < 1) dng->rows_per_strip = 1;
  if(dng->rows_per_strip > info->height) dng->rows_per_strip = info->height;
  dng->strip_count =
    (info->height + dng->rows_per_strip - 1) / dng->rows_per_strip;

  bool has_description = info->description_or_empty[0] != 0;
  bool has_date = info->date_time_exif_or_empty[0] != 0;
  bool has_noise = info->noise_profile_or_null != NULL;
  builder b;
  memset(&b, 0, sizeof b);
  b.dng = dng;
  b.entry_count = ALWAYS_WRITTEN_TAG_COUNT +
                  (has_description ? 1 : 0) +
                  (has_date ? 1 : 0) +
                  (has_noise ? 1 : 0);
  b.next_value_at = HEADER_BYTES +
                    ENTRY_COUNT_BYTES +
                    ENTRY_BYTES * b.entry_count +
                    NEXT_IFD_OFFSET_BYTES;

  memcpy(dng->fixed_header, "II*\0", 4);
  ft_write_little_endian32(dng->fixed_header + 4, HEADER_BYTES);
  ft_write_little_endian16(dng->fixed_header + HEADER_BYTES,
                           (uint16_t)b.entry_count);
  add_long(&b, TAG_NEW_SUBFILE_TYPE, SUBFILE_FULL_RESOLUTION);
  add_long(&b, TAG_IMAGE_WIDTH, info->width);
  add_long(&b, TAG_IMAGE_LENGTH, info->height);
  uint8_t bits[6];
  for(uint32_t i = 0; i < SAMPLES_PER_PIXEL; i++) {
    ft_write_little_endian16(bits + 2 * i, SAMPLE_BITS);
  }
  add(&b, TAG_BITS_PER_SAMPLE, TIFF_SHORT, SAMPLES_PER_PIXEL, bits, 6);
  add_short(&b, TAG_COMPRESSION, COMPRESSION_NONE);
  add_short(&b, TAG_PHOTOMETRIC, PHOTOMETRIC_LINEAR_RAW);
  if(has_description) {
    add_text(&b, TAG_IMAGE_DESCRIPTION, info->description_or_empty);
  }
  add_text(&b, TAG_MAKE, "Imacon");
  add_text(&b, TAG_MODEL, "Flextight Precision II");
  b.strip_offsets_entry_index = b.next_entry_index;
  add_long(&b, TAG_STRIP_OFFSETS, 0);
  add_short(&b, TAG_ORIENTATION, info->orientation);
  add_short(&b, TAG_SAMPLES_PER_PIXEL, SAMPLES_PER_PIXEL);
  add_long(&b, TAG_ROWS_PER_STRIP, dng->rows_per_strip);
  b.strip_byte_counts_entry_index = b.next_entry_index;
  add_long(&b, TAG_STRIP_BYTE_COUNTS, 0);
  uint32_t resolution_denominator = resolution_denominator_that_fits(info->ppi);
  uint32_t resolution_numerator =
    (uint32_t)(info->ppi * resolution_denominator + 0.5);
  add_rational(&b, TAG_X_RESOLUTION, resolution_numerator,
               resolution_denominator);
  add_rational(&b, TAG_Y_RESOLUTION, resolution_numerator,
               resolution_denominator);
  add_short(&b, TAG_PLANAR_CONFIGURATION, PLANAR_CONFIGURATION_CHUNKY);
  add_short(&b, TAG_RESOLUTION_UNIT, RESOLUTION_UNIT_INCH);
  add_text(&b, TAG_SOFTWARE, FT_DNG_STREAM_SOFTWARE);
  if(has_date) add_text(&b, TAG_DATE_TIME, info->date_time_exif_or_empty);
  static const uint8_t VERSION[4] = {1, 4, 0, 0};
  static const uint8_t BACKWARD[4] = {1, 1, 0, 0};
  add(&b, TAG_DNG_VERSION, TIFF_BYTE, 4, VERSION, 4);
  add(&b, TAG_DNG_BACKWARD_VERSION, TIFF_BYTE, 4, BACKWARD, 4);
  add_text(&b, TAG_UNIQUE_CAMERA_MODEL, "Imacon Flextight Precision II");
  uint8_t white[12];
  for(uint32_t i = 0; i < SAMPLES_PER_PIXEL; i++) {
    ft_write_little_endian32(white + 4 * i, WHITE_LEVEL);
  }
  add(&b, TAG_WHITE_LEVEL, TIFF_LONG, SAMPLES_PER_PIXEL, white, 12);
  uint8_t matrix[72];
  for(uint32_t i = 0; i < 9; i++) {
    ft_write_little_endian32(matrix + 8 * i,
                             (uint32_t)SRGB_FROM_XYZ_TIMES_DENOMINATOR[i]);
    ft_write_little_endian32(matrix + 8 * i + 4, COLOR_DENOMINATOR);
  }
  add(&b, TAG_COLOR_MATRIX1, TIFF_SRATIONAL, 9, matrix, 72);
  uint8_t neutral[24];
  for(uint32_t i = 0; i < SAMPLES_PER_PIXEL; i++) {
    ft_write_little_endian32(neutral + 8 * i, 1);
    ft_write_little_endian32(neutral + 8 * i + 4, 1);
  }
  add(&b, TAG_AS_SHOT_NEUTRAL, TIFF_RATIONAL, SAMPLES_PER_PIXEL, neutral, 24);
  add_short(&b, TAG_CALIBRATION_ILLUMINANT1, CALIBRATION_ILLUMINANT_D65);
  if(has_noise) {
    uint8_t noise[48];
    for(uint32_t i = 0; i < 6; i++) {
      write_little_endian_double(noise + 8 * i, info->noise_profile_or_null[i]);
    }
    add(&b, TAG_NOISE_PROFILE, TIFF_DOUBLE, 6, noise, 48);
  }
  if(b.is_value_area_full || b.next_entry_index != b.entry_count) {
    ft_fail(error, "dng: header does not fit");
    return -1;
  }
  ft_write_little_endian32(entry_at(&b, b.entry_count), NO_NEXT_IFD);

  dng->fixed_header_length = b.next_value_at;
  uint8_t* offsets = entry_at(&b, b.strip_offsets_entry_index);
  uint8_t* counts = entry_at(&b, b.strip_byte_counts_entry_index);
  ft_write_little_endian32(offsets + 4, dng->strip_count);
  ft_write_little_endian32(counts + 4, dng->strip_count);
  if(dng->strip_count == 1) {
    dng->first_row_at = dng->fixed_header_length;
    ft_write_little_endian32(offsets + 8, dng->first_row_at);
    ft_write_little_endian32(counts + 8, dng->row_bytes * info->height);
  } else {
    dng->strip_offsets_array_at = dng->fixed_header_length;
    dng->strip_byte_counts_array_at =
      dng->strip_offsets_array_at + 4 * dng->strip_count;
    dng->first_row_at = dng->strip_byte_counts_array_at + 4 * dng->strip_count;
    ft_write_little_endian32(offsets + 8, dng->strip_offsets_array_at);
    ft_write_little_endian32(counts + 8, dng->strip_byte_counts_array_at);
  }
  return 0;
}

uint32_t ft_dng_stream_header_length(const ft_dng_stream* dng) {
  return dng->first_row_at;
}

static uint32_t get_strip_offset(const ft_dng_stream* dng,
                                 uint32_t strip_index) {
  return dng->first_row_at + strip_index * dng->rows_per_strip * dng->row_bytes;
}

static uint32_t get_strip_byte_count(const ft_dng_stream* dng,
                                     uint32_t strip_index) {
  uint32_t rows = dng->rows_per_strip;
  if(strip_index + 1 == dng->strip_count) {
    rows = dng->height - strip_index * dng->rows_per_strip;
  }
  return rows * dng->row_bytes;
}

void ft_dng_stream_read_header(const ft_dng_stream* dng, uint64_t offset,
                               uint8_t* out, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    uint32_t at = (uint32_t)(offset + i);
    if(at < dng->fixed_header_length) {
      out[i] = dng->fixed_header[at];
      continue;
    }
    bool is_count = at >= dng->strip_byte_counts_array_at;
    uint32_t base =
      is_count ? dng->strip_byte_counts_array_at : dng->strip_offsets_array_at;
    uint32_t strip_index = (at - base) / 4;
    uint8_t word[4];
    ft_write_little_endian32(word, is_count
                                     ? get_strip_byte_count(dng, strip_index)
                                     : get_strip_offset(dng, strip_index));
    out[i] = word[(at - base) % 4];
  }
}

void ft_dng_stream_read_row(const uint16_t* row_samples_host_order,
                            uint64_t offset_in_row, uint8_t* out,
                            uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    uint64_t at = offset_in_row + i;
    uint16_t value = row_samples_host_order[at / 2];
    out[i] = (uint8_t)(at % 2 == 0 ? value & 0xff : value >> 8);
  }
}
