/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dng.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_endian.h"

#define SAMPLE_MAX 65535
#define MAX_IFD_ENTRIES 200
#define MAX_IMAGE_SIDE 100000
#define MAX_TAG_VALUE_BYTES 0x10000000u
#define SAMPLES_PER_PIXEL 3
#define SAMPLE_BITS 16
#define SAMPLE_BYTES 2
#define PIXEL_BYTES (SAMPLES_PER_PIXEL * SAMPLE_BYTES)
#define TIFF_HEADER_BYTES 8
#define IFD_ENTRY_COUNT_BYTES 2
#define IFD_ENTRY_BYTES 12
#define NEXT_IFD_OFFSET_BYTES 4
#define ENTRY_VALUE_OFFSET 8
#define ENTRY_INLINE_VALUE_MAX_BYTES 4
#define PHOTOMETRIC_LINEAR_RAW 34892
#define COMPRESSION_NONE 1
#define PLANAR_CONFIGURATION_CHUNKY 1
#define COLOR_MATRIX_VALUES 9
#define NOISE_PROFILE_PER_PLANE_VALUES 6
#define NOISE_PROFILE_SHARED_VALUES 2
#define ORIENTATION_MIN 1
#define ORIENTATION_MAX 8
#define ORIENTATION_DEFAULT 1

enum {
  TIFF_ASCII = 2,
  TIFF_SHORT = 3,
  TIFF_LONG = 4,
  TIFF_RATIONAL = 5,
  TIFF_SRATIONAL = 10,
  TIFF_DOUBLE = 12
};

enum {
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
  TAG_PLANAR_CONFIGURATION = 284,
  TAG_DNG_VERSION = 50706,
  TAG_COLOR_MATRIX1 = 50721,
  TAG_NOISE_PROFILE = 51041
};
static const uint32_t WANTED_TAGS[] = {TAG_IMAGE_WIDTH,
                                       TAG_IMAGE_LENGTH,
                                       TAG_BITS_PER_SAMPLE,
                                       TAG_COMPRESSION,
                                       TAG_PHOTOMETRIC,
                                       TAG_IMAGE_DESCRIPTION,
                                       TAG_MAKE,
                                       TAG_MODEL,
                                       TAG_STRIP_OFFSETS,
                                       TAG_ORIENTATION,
                                       TAG_SAMPLES_PER_PIXEL,
                                       TAG_ROWS_PER_STRIP,
                                       TAG_STRIP_BYTE_COUNTS,
                                       TAG_X_RESOLUTION,
                                       TAG_PLANAR_CONFIGURATION,
                                       TAG_DNG_VERSION,
                                       TAG_COLOR_MATRIX1,
                                       TAG_NOISE_PROFILE};
#define WANTED_TAG_COUNT (sizeof WANTED_TAGS / sizeof WANTED_TAGS[0])

uint16_t ft_quantise_dng_sample(float value) {
  if(value <= 0) return 0;
  if(value >= 1) return SAMPLE_MAX;
  return (uint16_t)(value * 65535.0f + 0.5f);
}

static int32_t read_twos_complement_little_endian32(const uint8_t* bytes) {
  return (int32_t)ft_read_little_endian32(bytes);
}

static size_t get_field_type_bytes(uint32_t field_type) {
  switch(field_type) {
    case TIFF_SHORT:
      return 2;
    case TIFF_LONG:
      return 4;
    case TIFF_RATIONAL:
    case TIFF_SRATIONAL:
    case TIFF_DOUBLE:
      return 8;
    default:
      return 1;
  }
}

typedef struct tag_reference {
  uint32_t field_type;
  uint32_t value_count;
  uint32_t value_offset;
} tag_reference;

static int32_t find_wanted_index(uint32_t tag) {
  for(size_t index = 0; index < WANTED_TAG_COUNT; index++) {
    if(WANTED_TAGS[index] == tag) return (int32_t)index;
  }
  return -1;
}

static const tag_reference* find_present_tag(const tag_reference* tags,
                                             uint32_t tag) {
  int32_t index = find_wanted_index(tag);
  if(index < 0 || tags[index].value_count == 0) return NULL;
  return &tags[index];
}

static bool read_short_or_long_value(const uint8_t* bytes,
                                     const tag_reference* tag_or_null,
                                     uint32_t value_index, uint32_t* value) {
  if(tag_or_null == NULL || value_index >= tag_or_null->value_count) {
    return false;
  }
  if(tag_or_null->field_type == TIFF_SHORT) {
    *value = ft_read_little_endian16(
      bytes + tag_or_null->value_offset + 2 * value_index);
    return true;
  }
  if(tag_or_null->field_type == TIFF_LONG) {
    *value = ft_read_little_endian32(
      bytes + tag_or_null->value_offset + 4 * value_index);
    return true;
  }
  return false;
}

static bool is_first_value_equal(const uint8_t* bytes,
                                 const tag_reference* tags, uint32_t tag,
                                 uint32_t expected) {
  uint32_t value;
  return read_short_or_long_value(bytes, find_present_tag(tags, tag), 0,
                                  &value) &&
         value == expected;
}

static int32_t fail_outside_header_or_file(uint64_t offset, uint64_t count,
                                           size_t header_length,
                                           uint64_t file_length,
                                           const char* file_cut_message,
                                           ft_err* error) {
  if(offset > file_length || count > file_length - offset) {
    return ft_fail(error, "%s", file_cut_message);
  }
  return ft_fail(error, "dng: the header reaches past the first %lu bytes",
                 (unsigned long)header_length);
}

static int32_t read_ifd(const uint8_t* bytes, size_t header_length,
                        uint64_t file_length, tag_reference* tags,
                        ft_err* error) {
  uint32_t ifd_offset = ft_read_little_endian32(bytes + 4);
  if(ifd_offset < TIFF_HEADER_BYTES ||
     ifd_offset > header_length ||
     header_length - ifd_offset < IFD_ENTRY_COUNT_BYTES) {
    if(ifd_offset < TIFF_HEADER_BYTES) {
      return ft_fail(error, "dng: bad IFD offset");
    }
    return fail_outside_header_or_file(ifd_offset, IFD_ENTRY_COUNT_BYTES,
                                       header_length, file_length,
                                       "dng: bad IFD offset", error);
  }
  uint32_t entry_count = ft_read_little_endian16(bytes + ifd_offset);
  if(entry_count > MAX_IFD_ENTRIES) {
    return ft_fail(error, "dng: truncated IFD");
  }
  if(header_length - ifd_offset - IFD_ENTRY_COUNT_BYTES <
     IFD_ENTRY_BYTES * (size_t)entry_count + NEXT_IFD_OFFSET_BYTES) {
    return fail_outside_header_or_file(
      ifd_offset,
      IFD_ENTRY_COUNT_BYTES +
        IFD_ENTRY_BYTES * (uint64_t)entry_count +
        NEXT_IFD_OFFSET_BYTES,
      header_length, file_length, "dng: truncated IFD", error);
  }
  for(uint32_t index = 0; index < entry_count; index++) {
    const uint8_t* entry =
      bytes + ifd_offset + IFD_ENTRY_COUNT_BYTES + IFD_ENTRY_BYTES * index;
    uint32_t tag = ft_read_little_endian16(entry);
    uint32_t field_type = ft_read_little_endian16(entry + 2);
    uint32_t value_count = ft_read_little_endian32(entry + 4);
    int32_t wanted = find_wanted_index(tag);
    if(wanted < 0 || value_count == 0) continue;
    size_t type_bytes = get_field_type_bytes(field_type);
    if(value_count > MAX_TAG_VALUE_BYTES / type_bytes) {
      return ft_fail(error, "dng: tag %u too large", (unsigned)tag);
    }
    size_t value_bytes = type_bytes * value_count;
    tag_reference* reference = &tags[wanted];
    reference->field_type = field_type;
    reference->value_count = value_count;
    if(value_bytes <= ENTRY_INLINE_VALUE_MAX_BYTES) {
      reference->value_offset = (uint32_t)(entry + ENTRY_VALUE_OFFSET - bytes);
    } else {
      reference->value_offset =
        ft_read_little_endian32(entry + ENTRY_VALUE_OFFSET);
    }
    if(reference->value_offset > header_length ||
       value_bytes > header_length - reference->value_offset) {
      char file_cut_message[48];
      snprintf(file_cut_message, sizeof file_cut_message,
               "dng: tag %u points past the end", (unsigned)tag);
      return fail_outside_header_or_file(reference->value_offset, value_bytes,
                                         header_length, file_length,
                                         file_cut_message, error);
    }
  }
  return 0;
}

static bool is_chunky_or_unset(const uint8_t* bytes,
                               const tag_reference* tags) {
  return find_present_tag(tags, TAG_PLANAR_CONFIGURATION) == NULL ||
         is_first_value_equal(bytes, tags, TAG_PLANAR_CONFIGURATION,
                              PLANAR_CONFIGURATION_CHUNKY);
}

static int32_t check_is_supported_subset(const uint8_t* bytes,
                                         const tag_reference* tags,
                                         ft_err* error) {
  if(find_present_tag(tags, TAG_DNG_VERSION) == NULL) {
    return ft_fail(error, "dng: no DNGVersion: not a DNG");
  }
  if(is_first_value_equal(bytes, tags, TAG_PHOTOMETRIC,
                          PHOTOMETRIC_LINEAR_RAW) == false) {
    return ft_fail(error, "dng: not LinearRaw (only this writer's DNGs)");
  }
  if(is_first_value_equal(bytes, tags, TAG_COMPRESSION, COMPRESSION_NONE) ==
     false) {
    return ft_fail(error, "dng: compressed (only uncompressed is read)");
  }
  if(is_first_value_equal(bytes, tags, TAG_SAMPLES_PER_PIXEL,
                          SAMPLES_PER_PIXEL) == false) {
    return ft_fail(error, "dng: not 3 samples per pixel");
  }
  if(is_chunky_or_unset(bytes, tags) == false) {
    return ft_fail(error, "dng: not chunky (interleaved) RGB");
  }
  for(uint32_t sample = 0; sample < SAMPLES_PER_PIXEL; sample++) {
    uint32_t bits;
    if(read_short_or_long_value(bytes,
                                find_present_tag(tags, TAG_BITS_PER_SAMPLE),
                                sample, &bits) == false ||
       bits != SAMPLE_BITS) {
      return ft_fail(error, "dng: not 16 bits per sample");
    }
  }
  return 0;
}

static void read_colour_matrix(const uint8_t* bytes, const tag_reference* tags,
                               ft_image* image) {
  const tag_reference* matrix = find_present_tag(tags, TAG_COLOR_MATRIX1);
  if(matrix == NULL ||
     matrix->field_type != TIFF_SRATIONAL ||
     matrix->value_count != COLOR_MATRIX_VALUES) {
    return;
  }
  for(uint32_t index = 0; index < COLOR_MATRIX_VALUES; index++) {
    const uint8_t* value = bytes + matrix->value_offset + 8 * index;
    int32_t numerator = read_twos_complement_little_endian32(value);
    int32_t denominator = read_twos_complement_little_endian32(value + 4);
    if(denominator != 0) {
      image->xyz_to_rgb[index] = (double)numerator / denominator;
    }
  }
}

static void read_text_tag(const uint8_t* bytes, const tag_reference* tags,
                          uint32_t tag, char* text,
                          size_t text_capacity_bytes) {
  const tag_reference* reference = find_present_tag(tags, tag);
  if(reference == NULL || reference->field_type != TIFF_ASCII) return;
  size_t length = reference->value_count < text_capacity_bytes
                    ? reference->value_count
                    : text_capacity_bytes - 1;
  memcpy(text, bytes + reference->value_offset, length);
  text[length] = '\0';
}

static double read_little_endian_double(const uint8_t* bytes) {
  uint64_t bits = (uint64_t)ft_read_little_endian32(bytes) |
                  (uint64_t)ft_read_little_endian32(bytes + 4) << 32;
  double value;
  memcpy(&value, &bits, sizeof bits);
  return value;
}

static bool read_noise_profile(const uint8_t* bytes, const tag_reference* tags,
                               double profile[NOISE_PROFILE_PER_PLANE_VALUES]) {
  const tag_reference* noise = find_present_tag(tags, TAG_NOISE_PROFILE);
  if(noise == NULL || noise->field_type != TIFF_DOUBLE) return false;
  if(noise->value_count != NOISE_PROFILE_PER_PLANE_VALUES &&
     noise->value_count != NOISE_PROFILE_SHARED_VALUES) {
    return false;
  }
  for(uint32_t index = 0; index < NOISE_PROFILE_PER_PLANE_VALUES; index++) {
    profile[index] = read_little_endian_double(
      bytes + noise->value_offset + 8 * (index % noise->value_count));
    bool is_slope = index % 2 == 0;
    if(!isfinite(profile[index]) ||
       (is_slope ? profile[index] < 0 : !(profile[index] > 0))) {
      return false;
    }
  }
  return true;
}

typedef struct layout {
  uint32_t width, height;
  size_t row_bytes;
  uint32_t rows_per_strip, strip_count;
  const tag_reference* strip_offsets;
  const tag_reference* strip_byte_counts;
} layout;

static uint32_t read_strip_offset_checked_by_read_layout(const uint8_t* bytes,
                                                         const layout* rows,
                                                         uint32_t strip_index) {
  uint32_t strip_offset = 0;
  read_short_or_long_value(bytes, rows->strip_offsets, strip_index,
                           &strip_offset);
  return strip_offset;
}

static uint32_t get_rows_in_strip(const layout* rows, uint32_t strip_index) {
  if(strip_index + 1 < rows->strip_count) return rows->rows_per_strip;
  return rows->height - strip_index * rows->rows_per_strip;
}

static int32_t check_strips_inside_file(const uint8_t* bytes,
                                        const layout* rows,
                                        uint64_t file_length, ft_err* error) {
  for(uint32_t strip = 0; strip < rows->strip_count; strip++) {
    uint32_t strip_rows = get_rows_in_strip(rows, strip);
    uint32_t strip_offset;
    uint32_t strip_bytes;
    double strip_rows_times_row_bytes_without_wrap =
      (double)strip_rows * rows->row_bytes;
    if(read_short_or_long_value(bytes, rows->strip_offsets, strip,
                                &strip_offset) == false ||
       read_short_or_long_value(bytes, rows->strip_byte_counts, strip,
                                &strip_bytes) == false ||
       strip_rows_times_row_bytes_without_wrap > (double)file_length ||
       strip_bytes != strip_rows * rows->row_bytes ||
       strip_offset > file_length ||
       strip_bytes > file_length - strip_offset) {
      return ft_fail(error, "dng: strip %u outside the file", (unsigned)strip);
    }
  }
  return 0;
}

static int32_t read_layout(const uint8_t* bytes, size_t header_length,
                           uint64_t file_length, tag_reference* tags,
                           layout* rows, ft_err* error) {
  memset(tags, 0, sizeof(tag_reference) * WANTED_TAG_COUNT);
  if(header_length < TIFF_HEADER_BYTES || memcmp(bytes, "II*\0", 4) != 0) {
    return ft_fail(error, "dng: not a little-endian TIFF");
  }
  if(read_ifd(bytes, header_length, file_length, tags, error) != 0) return -1;
  if(check_is_supported_subset(bytes, tags, error) != 0) return -1;

  uint32_t width;
  uint32_t height;
  if(read_short_or_long_value(bytes, find_present_tag(tags, TAG_IMAGE_WIDTH), 0,
                              &width) == false ||
     read_short_or_long_value(bytes, find_present_tag(tags, TAG_IMAGE_LENGTH),
                              0, &height) == false ||
     width < 1 ||
     height < 1 ||
     width > MAX_IMAGE_SIDE ||
     height > MAX_IMAGE_SIDE) {
    return ft_fail(error, "dng: bad size");
  }
  rows->width = width;
  rows->height = height;
  rows->row_bytes = (size_t)width * PIXEL_BYTES;
  if(read_short_or_long_value(bytes, find_present_tag(tags, TAG_ROWS_PER_STRIP),
                              0, &rows->rows_per_strip) == false ||
     rows->rows_per_strip < 1) {
    rows->rows_per_strip = height;
  }
  if(rows->rows_per_strip > height) rows->rows_per_strip = height;
  rows->strip_count =
    (height + rows->rows_per_strip - 1) / rows->rows_per_strip;
  rows->strip_offsets = find_present_tag(tags, TAG_STRIP_OFFSETS);
  rows->strip_byte_counts = find_present_tag(tags, TAG_STRIP_BYTE_COUNTS);
  if(rows->strip_offsets == NULL ||
     rows->strip_byte_counts == NULL ||
     rows->strip_offsets->value_count != rows->strip_count ||
     rows->strip_byte_counts->value_count != rows->strip_count) {
    return ft_fail(error, "dng: strip tags do not match the size");
  }
  if(check_strips_inside_file(bytes, rows, file_length, error) != 0) {
    return -1;
  }
  double pixel_bytes_without_wrap = (double)width * height * PIXEL_BYTES;
  if(pixel_bytes_without_wrap > (double)file_length) {
    return ft_fail(error, "dng: %ux%u pixels do not fit in the file",
                   (unsigned)width, (unsigned)height);
  }
  return 0;
}

static double read_x_resolution_or_0(const uint8_t* bytes,
                                     const tag_reference* tags) {
  const tag_reference* resolution = find_present_tag(tags, TAG_X_RESOLUTION);
  if(resolution == NULL || resolution->field_type != TIFF_RATIONAL) return 0;
  uint32_t numerator =
    ft_read_little_endian32(bytes + resolution->value_offset);
  uint32_t denominator =
    ft_read_little_endian32(bytes + resolution->value_offset + 4);
  if(denominator == 0) return 0;
  return (double)numerator / denominator;
}

int32_t ft_parse_dng(const uint8_t* bytes, size_t length,
                     ft_image* initialised_image, ft_err* error) {
  ft_image* image = initialised_image;
  tag_reference tags[WANTED_TAG_COUNT];
  layout rows;
  if(read_layout(bytes, length, length, tags, &rows, error) != 0) return -1;
  if(ft_allocate_image(image, rows.width, rows.height, error) != 0) return -1;
  for(uint32_t strip = 0; strip < rows.strip_count; strip++) {
    uint32_t strip_offset =
      read_strip_offset_checked_by_read_layout(bytes, &rows, strip);
    float* target =
      image->pixels +
      (size_t)strip * rows.rows_per_strip * rows.width * SAMPLES_PER_PIXEL;
    size_t sample_count =
      (size_t)get_rows_in_strip(&rows, strip) * rows.width * SAMPLES_PER_PIXEL;
    for(size_t sample = 0; sample < sample_count; sample++) {
      uint32_t value =
        ft_read_little_endian16(bytes + strip_offset + SAMPLE_BYTES * sample);
      target[sample] = (float)value / 65535.0f;
    }
  }

  double ppi = read_x_resolution_or_0(bytes, tags);
  if(ppi > 0) image->output_ppi_or_0 = ppi;
  read_colour_matrix(bytes, tags, image);
  read_text_tag(bytes, tags, TAG_IMAGE_DESCRIPTION, image->description,
                sizeof image->description);
  read_text_tag(bytes, tags, TAG_MAKE, image->make, sizeof image->make);
  read_text_tag(bytes, tags, TAG_MODEL, image->model, sizeof image->model);
  image->has_noise_profile =
    read_noise_profile(bytes, tags, image->noise_profile);
  return 0;
}

static int32_t check_strips_in_one_run(const uint8_t* bytes, const layout* rows,
                                       uint32_t first_offset, ft_err* error) {
  uint64_t expected = first_offset;
  for(uint32_t strip = 0; strip < rows->strip_count; strip++) {
    uint32_t strip_offset = 0;
    read_short_or_long_value(bytes, rows->strip_offsets, strip, &strip_offset);
    if(strip_offset != expected) {
      return ft_fail(error,
                     "dng: strip %u not after strip %u (the strips are "
                     "not in one run)",
                     (unsigned)strip, (unsigned)strip - 1);
    }
    expected += (uint64_t)get_rows_in_strip(rows, strip) * rows->row_bytes;
  }
  return 0;
}

int32_t ft_parse_dng_header(const uint8_t* file_start, size_t file_start_length,
                            uint64_t file_length, ft_dng_header* header,
                            ft_err* error) {
  tag_reference tags[WANTED_TAG_COUNT];
  layout rows;
  memset(header, 0, sizeof *header);
  if(file_start_length > file_length) {
    return ft_fail(error, "dng: more header than file");
  }
  if(read_layout(file_start, file_start_length, file_length, tags, &rows,
                 error) != 0) {
    return -1;
  }
  uint32_t first_offset =
    read_strip_offset_checked_by_read_layout(file_start, &rows, 0);
  if(check_strips_in_one_run(file_start, &rows, first_offset, error) != 0) {
    return -1;
  }
  header->columns = rows.width;
  header->rows = rows.height;
  header->row_bytes = rows.width * PIXEL_BYTES;
  header->data_offset = first_offset;
  header->ppi = read_x_resolution_or_0(file_start, tags);
  uint32_t orientation = 0;
  header->orientation = ORIENTATION_DEFAULT;
  if(read_short_or_long_value(
       file_start, find_present_tag(tags, TAG_ORIENTATION), 0, &orientation) &&
     orientation >= ORIENTATION_MIN &&
     orientation <= ORIENTATION_MAX) {
    header->orientation = (uint16_t)orientation;
  }
  read_text_tag(file_start, tags, TAG_IMAGE_DESCRIPTION, header->description,
                sizeof header->description);
  header->has_noise_profile = read_noise_profile(
    file_start, tags, header->noise_profile_slope_offset_rgb);
  return 0;
}
