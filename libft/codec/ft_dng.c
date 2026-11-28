/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Tags per the DNG 1.4 specification (Adobe, 2012) and TIFF 6.0. */
#include "ft_dng.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_endian.h"

/* the largest 16-bit sample */
#define SAMPLE_MAX 65535
/* the reader refuses more tags than this, or images wider or taller */
#define MAX_TAG_COUNT 200
#define MAX_IMAGE_SIDE 100000
/* the reader refuses a tag with more value bytes than this */
#define MAX_TAG_BYTES 0x10000000u
/* bytes per pixel: 3 samples of 16 bits */
#define PIXEL_BYTES 6
/* PhotometricInterpretation LinearRaw */
#define PHOTOMETRIC_LINEAR_RAW 34892

/* the TIFF field types the reader looks at */
enum {
  TIFF_ASCII = 2,
  TIFF_SHORT = 3,
  TIFF_LONG = 4,
  TIFF_RATIONAL = 5,
  TIFF_SRATIONAL = 10,
  TIFF_DOUBLE = 12
};

/* the tags the reader looks at */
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
  /* + 0.5 rounds to the nearest */
  return (uint16_t)(value * 65535.0f + 0.5f);
}

/* ------------------------------------------------------------- reader */

/* bytes per value of a field type */
static size_t get_type_size(uint32_t type) {
  switch(type) {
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

/* Where a tag's values are in the file. */
typedef struct tag_reference {
  /* the field type, TIFF_* */
  uint32_t type;
  /* values; 0 = the file has no such tag */
  uint32_t count;
  /* the file offset of the value bytes */
  uint32_t offset;
} tag_reference;

/* the index of tag in WANTED_TAGS; -1 when the reader ignores it */
static int32_t find_wanted_index(uint32_t tag) {
  for(size_t index = 0; index < WANTED_TAG_COUNT; index++) {
    if(WANTED_TAGS[index] == tag) return (int32_t)index;
  }
  return -1;
}

/* the tag's reference; NULL when the file has no such tag */
static const tag_reference* find_tag(const tag_reference* tags, uint32_t tag) {
  int32_t index = find_wanted_index(tag);
  if(index < 0 || tags[index].count == 0) return NULL;
  return &tags[index];
}

/* Read value number index of a SHORT or LONG tag.
 * Returns false when there is no such tag or value, or another type. */
static bool read_tag_value(const uint8_t* bytes, const tag_reference* tag,
                           uint32_t index, uint32_t* value) {
  if(tag == NULL || index >= tag->count) return false;
  if(tag->type == TIFF_SHORT) {
    *value = ft_read_little_endian16(bytes + tag->offset + 2 * index);
    return true;
  }
  if(tag->type == TIFF_LONG) {
    *value = ft_read_little_endian32(bytes + tag->offset + 4 * index);
    return true;
  }
  return false;
}

/* is tag's first value present and equal to expected? */
static bool has_tag_value(const uint8_t* bytes, const tag_reference* tags,
                          uint32_t tag, uint32_t expected) {
  uint32_t value;
  return read_tag_value(bytes, find_tag(tags, tag), 0, &value) &&
         value == expected;
}

/* The failure for bytes [offset, offset + count) that are not all in
 * the first length bytes: past the file's end (file_length) the file is
 * cut (what), else only the header read so far is too short. Always -1. */
static int32_t fail_outside(uint64_t offset, uint64_t count, size_t length,
                            uint64_t file_length, const char* what,
                            ft_err* error) {
  if(offset > file_length || count > file_length - offset) {
    return ft_fail(error, "%s", what);
  }
  return ft_fail(error, "dng: the header reaches past the first %lu bytes",
                 (unsigned long)length);
}

/* Read the IFD's entries for the wanted tags into tags[], checking every
 * value lies inside the first length bytes (of a file of file_length).
 * Returns 0, or -1 with error filled. */
static int32_t read_ifd(const uint8_t* bytes, size_t length,
                        uint64_t file_length, tag_reference* tags,
                        ft_err* error) {
  uint32_t ifd_offset = ft_read_little_endian32(bytes + 4);
  if(ifd_offset < 8 || ifd_offset > length || length - ifd_offset < 2) {
    if(ifd_offset < 8) return ft_fail(error, "dng: bad IFD offset");
    return fail_outside(ifd_offset, 2, length, file_length,
                        "dng: bad IFD offset", error);
  }
  uint32_t entry_count = ft_read_little_endian16(bytes + ifd_offset);
  /* each entry is 12 bytes; 4 more for the next-IFD offset */
  if(entry_count > MAX_TAG_COUNT) return ft_fail(error, "dng: truncated IFD");
  if(length - ifd_offset - 2 < 12 * (size_t)entry_count + 4) {
    return fail_outside(ifd_offset, 2 + 12 * (uint64_t)entry_count + 4, length,
                        file_length, "dng: truncated IFD", error);
  }
  for(uint32_t index = 0; index < entry_count; index++) {
    const uint8_t* entry = bytes + ifd_offset + 2 + 12 * index;
    uint32_t tag = ft_read_little_endian16(entry);
    uint32_t type = ft_read_little_endian16(entry + 2);
    uint32_t count = ft_read_little_endian32(entry + 4);
    int32_t wanted = find_wanted_index(tag);
    if(wanted < 0 || count == 0) continue;
    size_t type_size = get_type_size(type);
    if(count > MAX_TAG_BYTES / type_size) {
      return ft_fail(error, "dng: tag %u too large", (unsigned)tag);
    }
    size_t value_bytes = type_size * count;
    tag_reference* reference = &tags[wanted];
    reference->type = type;
    reference->count = count;
    /* up to 4 bytes sit in the entry itself; more are elsewhere */
    if(value_bytes <= 4) {
      reference->offset = (uint32_t)(entry + 8 - bytes);
    } else {
      reference->offset = ft_read_little_endian32(entry + 8);
    }
    if(reference->offset > length || value_bytes > length - reference->offset) {
      char what[48];
      snprintf(what, sizeof what, "dng: tag %u points past the end",
               (unsigned)tag);
      return fail_outside(reference->offset, value_bytes, length, file_length,
                          what, error);
    }
  }
  return 0;
}

/* Check the file is the subset this reader takes.
 * Returns 0, or -1 with error filled. */
static int32_t check_format(const uint8_t* bytes, const tag_reference* tags,
                            ft_err* error) {
  if(find_tag(tags, TAG_DNG_VERSION) == NULL) {
    return ft_fail(error, "dng: no DNGVersion: not a DNG");
  }
  if(has_tag_value(bytes, tags, TAG_PHOTOMETRIC, PHOTOMETRIC_LINEAR_RAW) ==
     false) {
    return ft_fail(error, "dng: not LinearRaw (only this writer's DNGs)");
  }
  /* compression 1 = none */
  if(has_tag_value(bytes, tags, TAG_COMPRESSION, 1) == false) {
    return ft_fail(error, "dng: compressed (only uncompressed is read)");
  }
  if(has_tag_value(bytes, tags, TAG_SAMPLES_PER_PIXEL, 3) == false) {
    return ft_fail(error, "dng: not 3 samples per pixel");
  }
  /* planar configuration 1 = chunky; missing means chunky too */
  if(find_tag(tags, TAG_PLANAR_CONFIGURATION) != NULL &&
     has_tag_value(bytes, tags, TAG_PLANAR_CONFIGURATION, 1) == false) {
    return ft_fail(error, "dng: not chunky (interleaved) RGB");
  }
  for(uint32_t sample = 0; sample < 3; sample++) {
    uint32_t bits;
    if(read_tag_value(bytes, find_tag(tags, TAG_BITS_PER_SAMPLE), sample,
                      &bits) == false ||
       bits != 16) {
      return ft_fail(error, "dng: not 16 bits per sample");
    }
  }
  return 0;
}

/* Read ColorMatrix1: 9 signed rationals. */
static void read_colour_matrix(const uint8_t* bytes, const tag_reference* tags,
                               ft_image* image) {
  const tag_reference* matrix = find_tag(tags, TAG_COLOR_MATRIX1);
  if(matrix == NULL || matrix->type != TIFF_SRATIONAL || matrix->count != 9) {
    return;
  }
  for(uint32_t index = 0; index < 9; index++) {
    const uint8_t* value = bytes + matrix->offset + 8 * index;
    /* SRATIONAL: two's complement, so the casts give the signed value */
    int32_t numerator = (int32_t)ft_read_little_endian32(value);
    int32_t denominator = (int32_t)ft_read_little_endian32(value + 4);
    if(denominator != 0) {
      image->xyz_to_rgb[index] = (double)numerator / denominator;
    }
  }
}

/* Copy a text tag into text (capacity bytes), cut to fit. */
static void read_text_tag(const uint8_t* bytes, const tag_reference* tags,
                          uint32_t tag, char* text, size_t capacity) {
  const tag_reference* reference = find_tag(tags, tag);
  if(reference == NULL || reference->type != TIFF_ASCII) return;
  size_t length = reference->count < capacity ? reference->count : capacity - 1;
  memcpy(text, bytes + reference->offset, length);
  text[length] = '\0';
}

/* NoiseProfile: DOUBLE pairs S, O, one per plane (6) or one for all
 * (2), into profile; false when the file has none or a value is not a
 * noise model (S < 0, O <= 0, not finite) */
static bool read_noise_profile(const uint8_t* bytes, const tag_reference* tags,
                               double profile[6]) {
  const tag_reference* noise = find_tag(tags, TAG_NOISE_PROFILE);
  if(noise == NULL || noise->type != TIFF_DOUBLE) return false;
  if(noise->count != 6 && noise->count != 2) return false;
  for(uint32_t index = 0; index < 6; index++) {
    const uint8_t* value = bytes + noise->offset + 8 * (index % noise->count);
    uint64_t bits = (uint64_t)ft_read_little_endian32(value) |
                    (uint64_t)ft_read_little_endian32(value + 4) << 32;
    memcpy(&profile[index], &bits, sizeof bits);
    bool is_slope = index % 2 == 0;
    if(!isfinite(profile[index]) ||
       (is_slope ? profile[index] < 0 : !(profile[index] > 0))) {
      return false;
    }
  }
  return true;
}

/* A DNG's rows as its IFD lays them out (read_layout). */
typedef struct layout {
  /* pixels per row, rows */
  uint32_t width, height;
  /* bytes per row */
  size_t row_bytes;
  /* rows per strip (the last may hold fewer), strips */
  uint32_t rows_per_strip, strip_count;
  /* the strips' offsets and byte counts */
  const tag_reference* offsets;
  const tag_reference* byte_counts;
} layout;

/* rows in strip number strip of the layout */
static uint32_t get_strip_rows(const layout* rows, uint32_t strip) {
  if(strip + 1 < rows->strip_count) return rows->rows_per_strip;
  return rows->height - strip * rows->rows_per_strip;
}

/* Read the header in bytes (the first length bytes of a file of
 * file_length bytes): the TIFF magic, the IFD (every value inside
 * length), the format this reader takes, the size and the strips, each
 * inside file_length, and the pixels fitting in it. tags receives the
 * IFD's wanted tags, rows the layout. Returns 0, or -1 with error filled. */
static int32_t read_layout(const uint8_t* bytes, size_t length,
                           uint64_t file_length, tag_reference* tags,
                           layout* rows, ft_err* error) {
  memset(tags, 0, sizeof(tag_reference) * WANTED_TAG_COUNT);
  if(length < 8 || memcmp(bytes, "II*\0", 4) != 0) {
    return ft_fail(error, "dng: not a little-endian TIFF");
  }
  if(read_ifd(bytes, length, file_length, tags, error) != 0) return -1;
  if(check_format(bytes, tags, error) != 0) return -1;

  uint32_t width;
  uint32_t height;
  if(read_tag_value(bytes, find_tag(tags, TAG_IMAGE_WIDTH), 0, &width) ==
       false ||
     read_tag_value(bytes, find_tag(tags, TAG_IMAGE_LENGTH), 0, &height) ==
       false ||
     width < 1 ||
     height < 1 ||
     width > MAX_IMAGE_SIDE ||
     height > MAX_IMAGE_SIDE) {
    return ft_fail(error, "dng: bad size");
  }
  rows->width = width;
  rows->height = height;
  rows->row_bytes = (size_t)width * PIXEL_BYTES;
  if(read_tag_value(bytes, find_tag(tags, TAG_ROWS_PER_STRIP), 0,
                    &rows->rows_per_strip) == false ||
     rows->rows_per_strip < 1) {
    rows->rows_per_strip = height;
  }
  /* more rows per strip than the image has: one strip, all of them */
  if(rows->rows_per_strip > height) rows->rows_per_strip = height;
  rows->strip_count =
    (height + rows->rows_per_strip - 1) / rows->rows_per_strip;
  rows->offsets = find_tag(tags, TAG_STRIP_OFFSETS);
  rows->byte_counts = find_tag(tags, TAG_STRIP_BYTE_COUNTS);
  if(rows->offsets == NULL ||
     rows->byte_counts == NULL ||
     rows->offsets->count != rows->strip_count ||
     rows->byte_counts->count != rows->strip_count) {
    return ft_fail(error, "dng: strip tags do not match the size");
  }

  /* check every strip lies in the file before anything is allocated */
  for(uint32_t strip = 0; strip < rows->strip_count; strip++) {
    uint32_t strip_rows = get_strip_rows(rows, strip);
    uint32_t strip_offset;
    uint32_t strip_bytes;
    /* in double: strip_rows x row_bytes may wrap on 32 bits */
    if(read_tag_value(bytes, rows->offsets, strip, &strip_offset) == false ||
       read_tag_value(bytes, rows->byte_counts, strip, &strip_bytes) == false ||
       (double)strip_rows * rows->row_bytes > (double)file_length ||
       strip_bytes != strip_rows * rows->row_bytes ||
       strip_offset > file_length ||
       strip_bytes > file_length - strip_offset) {
      return ft_fail(error, "dng: strip %u outside the file", (unsigned)strip);
    }
  }
  /* Strips may overlap, so they alone do not bound width x height: the
   * pixels must fit in the file (in double: no wrap on 32 bits). */
  if((double)width * height * PIXEL_BYTES > (double)file_length) {
    return ft_fail(error, "dng: %ux%u pixels do not fit in the file",
                   (unsigned)width, (unsigned)height);
  }
  return 0;
}

/* XResolution as a number (0: none) */
static double read_resolution(const uint8_t* bytes, const tag_reference* tags) {
  const tag_reference* resolution = find_tag(tags, TAG_X_RESOLUTION);
  if(resolution == NULL || resolution->type != TIFF_RATIONAL) return 0;
  uint32_t numerator = ft_read_little_endian32(bytes + resolution->offset);
  uint32_t denominator =
    ft_read_little_endian32(bytes + resolution->offset + 4);
  if(denominator == 0) return 0;
  return (double)numerator / denominator;
}

int32_t ft_parse_dng(const uint8_t* bytes, size_t length, ft_image* image,
                     ft_err* error) {
  tag_reference tags[WANTED_TAG_COUNT];
  layout rows;
  if(read_layout(bytes, length, length, tags, &rows, error) != 0) return -1;
  if(ft_allocate_image(image, rows.width, rows.height, error) != 0) return -1;
  for(uint32_t strip = 0; strip < rows.strip_count; strip++) {
    /* read_layout checked every strip's offset is there */
    uint32_t strip_offset = 0;
    read_tag_value(bytes, rows.offsets, strip, &strip_offset);
    float* target =
      image->pixels + (size_t)strip * rows.rows_per_strip * rows.width * 3;
    size_t sample_count = (size_t)get_strip_rows(&rows, strip) * rows.width * 3;
    for(size_t sample = 0; sample < sample_count; sample++) {
      uint32_t value =
        ft_read_little_endian16(bytes + strip_offset + 2 * sample);
      target[sample] = (float)value / 65535.0f;
    }
  }

  double ppi = read_resolution(bytes, tags);
  if(ppi > 0) image->ppi = ppi;
  read_colour_matrix(bytes, tags, image);
  read_text_tag(bytes, tags, TAG_IMAGE_DESCRIPTION, image->description,
                sizeof image->description);
  read_text_tag(bytes, tags, TAG_MAKE, image->make, sizeof image->make);
  read_text_tag(bytes, tags, TAG_MODEL, image->model, sizeof image->model);
  image->has_noise_profile =
    read_noise_profile(bytes, tags, image->noise_profile);
  return 0;
}

int32_t ft_parse_dng_header(const uint8_t* head, size_t head_length,
                            uint64_t file_length, ft_dng_header* header,
                            ft_err* error) {
  tag_reference tags[WANTED_TAG_COUNT];
  layout rows;
  memset(header, 0, sizeof *header);
  if(head_length > file_length) {
    return ft_fail(error, "dng: more header than file");
  }
  if(read_layout(head, head_length, file_length, tags, &rows, error) != 0) {
    return -1;
  }
  /* the strips one after the other: strip k starts where k - 1 ends */
  /* read_layout checked every strip's offset is there */
  uint32_t first_offset = 0;
  read_tag_value(head, rows.offsets, 0, &first_offset);
  uint64_t expected = first_offset;
  for(uint32_t strip = 0; strip < rows.strip_count; strip++) {
    uint32_t strip_offset = 0;
    read_tag_value(head, rows.offsets, strip, &strip_offset);
    if(strip_offset != expected) {
      return ft_fail(error,
                     "dng: strip %u not after strip %u (the strips are "
                     "not in one run)",
                     (unsigned)strip, (unsigned)strip - 1);
    }
    expected += (uint64_t)get_strip_rows(&rows, strip) * rows.row_bytes;
  }
  header->columns = rows.width;
  header->rows = rows.height;
  /* safe: width <= MAX_IMAGE_SIDE, so x 6 fits 32 bits */
  header->row_bytes = (uint32_t)rows.row_bytes;
  header->data_offset = first_offset;
  header->ppi = read_resolution(head, tags);
  uint32_t orientation = 0;
  header->orientation = 1;
  if(read_tag_value(head, find_tag(tags, TAG_ORIENTATION), 0, &orientation) &&
     orientation >= 1 &&
     orientation <= 8) {
    /* safe: 1..8 */
    header->orientation = (uint16_t)orientation;
  }
  read_text_tag(head, tags, TAG_IMAGE_DESCRIPTION, header->description,
                sizeof header->description);
  header->has_noise_profile =
    read_noise_profile(head, tags, header->noise_profile);
  return 0;
}
