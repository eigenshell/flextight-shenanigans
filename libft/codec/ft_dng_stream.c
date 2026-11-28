/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dng_stream.h"

#include <string.h>

#include "ft_endian.h"

/* aim for strips of about this many bytes */
#define STRIP_BYTES 262144
/* classic TIFF offsets are 32 bits: stay under 4 GB */
#define MAX_FILE_BYTES 4000000000ull
#define HEADER_BYTES 8
#define ENTRY_BYTES 12
/* field types */
enum {
  TIFF_BYTE = 1,
  TIFF_ASCII = 2,
  TIFF_SHORT = 3,
  TIFF_LONG = 4,
  TIFF_RATIONAL = 5,
  TIFF_SRATIONAL = 10,
  TIFF_DOUBLE = 12
};
/* ColorMatrix1: ft_image's SRGB_FROM_XYZ x 10^7 */
static const int32_t COLOR_MATRIX[9] = {32404542, -15371385, -4985314,
                                        -9692660, 18760108,  415560,
                                        556434,   -2040259,  10572252};
#define COLOR_DENOMINATOR 10000000
#define RESOLUTION_DENOMINATOR 1000

typedef struct builder {
  ft_dng_stream* dng;
  uint32_t entry, entries, value_at;
  bool is_full;
  /* the strip entries, patched once the arrays have a place */
  uint32_t offsets_entry, counts_entry;
} builder;

static uint8_t* entry_at(builder* b, uint32_t index) {
  return b->dng->fixed + HEADER_BYTES + 2 + ENTRY_BYTES * index;
}

static void add(builder* b, uint16_t tag, uint16_t type, uint32_t count,
                const uint8_t* bytes, uint32_t length) {
  uint8_t* e = entry_at(b, b->entry);
  ft_write_little_endian16(e, tag);
  ft_write_little_endian16(e + 2, type);
  ft_write_little_endian32(e + 4, count);
  memset(e + 8, 0, 4);
  if(length <= 4) {
    memcpy(e + 8, bytes, length);
  } else if(b->value_at + length + 1 > FT_DNG_STREAM_FIXED_MAX) {
    b->is_full = true;
  } else {
    ft_write_little_endian32(e + 8, b->value_at);
    memcpy(b->dng->fixed + b->value_at, bytes, length);
    /* values start on a word */
    b->value_at += (length + 1) & ~1u;
  }
  b->entry++;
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

/* an IEEE 754 double, little-endian */
static void write_double(uint8_t* bytes, double value) {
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

int32_t ft_dng_stream_init(ft_dng_stream* dng, const ft_dng_stream_info* info,
                           ft_err* error) {
  memset(dng, 0, sizeof *dng);
  if(info->width == 0 || info->height == 0) {
    ft_fail(error, "dng: empty image");
    return -1;
  }
  uint64_t row_bytes = (uint64_t)info->width * FT_DNG_STREAM_PIXEL_BYTES;
  if(row_bytes * info->height + 65536 > MAX_FILE_BYTES) {
    ft_fail(error, "dng: %u x %u is over 4 GB", (unsigned)info->width,
            (unsigned)info->height);
    return -1;
  }
  if(strlen(info->description) >= FT_DNG_STREAM_DESCRIPTION_MAX) {
    ft_fail(error, "dng: description too long");
    return -1;
  }
  /* TIFF 6.0: Orientation is 1..8 */
  if(info->orientation < 1 || info->orientation > 8) {
    return ft_fail(error, "dng: orientation %u", (unsigned)info->orientation);
  }
  dng->row_bytes = (uint32_t)row_bytes;
  dng->height = info->height;
  dng->rows_per_strip = STRIP_BYTES / dng->row_bytes;
  if(dng->rows_per_strip < 1) dng->rows_per_strip = 1;
  if(dng->rows_per_strip > info->height) dng->rows_per_strip = info->height;
  dng->strip_count =
    (info->height + dng->rows_per_strip - 1) / dng->rows_per_strip;

  bool has_description = info->description[0] != 0;
  bool has_date = info->date_time[0] != 0;
  bool has_noise = info->noise_profile != NULL;
  builder b;
  memset(&b, 0, sizeof b);
  b.dng = dng;
  b.entries =
    25 + (has_description ? 1 : 0) + (has_date ? 1 : 0) + (has_noise ? 1 : 0);
  b.value_at = HEADER_BYTES + 2 + ENTRY_BYTES * b.entries + 4;

  memcpy(dng->fixed, "II*\0", 4);
  ft_write_little_endian32(dng->fixed + 4, HEADER_BYTES);
  ft_write_little_endian16(dng->fixed + HEADER_BYTES, (uint16_t)b.entries);
  /* ascending tags: 25, with ImageDescription, DateTime and
   * NoiseProfile when given */
  add_long(&b, 254, 0);
  add_long(&b, 256, info->width);
  add_long(&b, 257, info->height);
  uint8_t bits[6];
  for(uint32_t i = 0; i < 3; i++) ft_write_little_endian16(bits + 2 * i, 16);
  add(&b, 258, TIFF_SHORT, 3, bits, 6);
  add_short(&b, 259, 1);
  add_short(&b, 262, 34892);
  if(has_description) add_text(&b, 270, info->description);
  add_text(&b, 271, "Imacon");
  add_text(&b, 272, "Flextight Precision II");
  b.offsets_entry = b.entry;
  add_long(&b, 273, 0);
  add_short(&b, 274, info->orientation);
  add_short(&b, 277, 3);
  add_long(&b, 278, dng->rows_per_strip);
  b.counts_entry = b.entry;
  add_long(&b, 279, 0);
  add_rational(&b, 282, info->ppi * RESOLUTION_DENOMINATOR,
               RESOLUTION_DENOMINATOR);
  add_rational(&b, 283, info->ppi * RESOLUTION_DENOMINATOR,
               RESOLUTION_DENOMINATOR);
  add_short(&b, 284, 1);
  add_short(&b, 296, 2);
  add_text(&b, 305, FT_DNG_STREAM_SOFTWARE);
  if(has_date) add_text(&b, 306, info->date_time);
  static const uint8_t VERSION[4] = {1, 4, 0, 0};
  static const uint8_t BACKWARD[4] = {1, 1, 0, 0};
  add(&b, 50706, TIFF_BYTE, 4, VERSION, 4);
  add(&b, 50707, TIFF_BYTE, 4, BACKWARD, 4);
  add_text(&b, 50708, "Imacon Flextight Precision II");
  uint8_t white[12];
  for(uint32_t i = 0; i < 3; i++)
    ft_write_little_endian32(white + 4 * i, 65535);
  add(&b, 50717, TIFF_LONG, 3, white, 12);
  uint8_t matrix[72];
  for(uint32_t i = 0; i < 9; i++) {
    ft_write_little_endian32(matrix + 8 * i, (uint32_t)COLOR_MATRIX[i]);
    ft_write_little_endian32(matrix + 8 * i + 4, COLOR_DENOMINATOR);
  }
  add(&b, 50721, TIFF_SRATIONAL, 9, matrix, 72);
  uint8_t neutral[24];
  for(uint32_t i = 0; i < 3; i++) {
    ft_write_little_endian32(neutral + 8 * i, 1);
    ft_write_little_endian32(neutral + 8 * i + 4, 1);
  }
  add(&b, 50728, TIFF_RATIONAL, 3, neutral, 24);
  add_short(&b, 50778, 21);
  if(has_noise) {
    uint8_t noise[48];
    for(uint32_t i = 0; i < 6; i++)
      write_double(noise + 8 * i, info->noise_profile[i]);
    add(&b, 51041, TIFF_DOUBLE, 6, noise, 48);
  }
  if(b.is_full || b.entry != b.entries) {
    ft_fail(error, "dng: header does not fit");
    return -1;
  }
  /* no next IFD */
  ft_write_little_endian32(entry_at(&b, b.entries), 0);

  dng->fixed_length = b.value_at;
  uint8_t* offsets = entry_at(&b, b.offsets_entry);
  uint8_t* counts = entry_at(&b, b.counts_entry);
  ft_write_little_endian32(offsets + 4, dng->strip_count);
  ft_write_little_endian32(counts + 4, dng->strip_count);
  if(dng->strip_count == 1) {
    dng->data_at = dng->fixed_length;
    ft_write_little_endian32(offsets + 8, dng->data_at);
    ft_write_little_endian32(counts + 8, dng->row_bytes * info->height);
  } else {
    dng->offsets_at = dng->fixed_length;
    dng->counts_at = dng->offsets_at + 4 * dng->strip_count;
    dng->data_at = dng->counts_at + 4 * dng->strip_count;
    ft_write_little_endian32(offsets + 8, dng->offsets_at);
    ft_write_little_endian32(counts + 8, dng->counts_at);
  }
  return 0;
}

uint32_t ft_dng_stream_header_length(const ft_dng_stream* dng) {
  return dng->data_at;
}

/* the 4-byte value at array index of the offsets (is_count false) or
 * the counts */
static uint32_t array_value(const ft_dng_stream* dng, uint32_t index,
                            bool is_count) {
  if(is_count == false) {
    return dng->data_at + index * dng->rows_per_strip * dng->row_bytes;
  }
  uint32_t rows = dng->rows_per_strip;
  if(index + 1 == dng->strip_count) {
    rows = dng->height - index * dng->rows_per_strip;
  }
  return rows * dng->row_bytes;
}

void ft_dng_stream_read_header(const ft_dng_stream* dng, uint64_t offset,
                               uint8_t* out, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    uint32_t at = (uint32_t)(offset + i);
    if(at < dng->fixed_length) {
      out[i] = dng->fixed[at];
      continue;
    }
    bool is_count = at >= dng->counts_at;
    uint32_t base = is_count ? dng->counts_at : dng->offsets_at;
    uint8_t word[4];
    ft_write_little_endian32(word, array_value(dng, (at - base) / 4, is_count));
    out[i] = word[(at - base) % 4];
  }
}

void ft_dng_stream_read_row(const uint16_t* row, uint64_t offset, uint8_t* out,
                            uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    uint64_t at = offset + i;
    uint16_t value = row[at / 2];
    out[i] = (uint8_t)(at % 2 == 0 ? value & 0xff : value >> 8);
  }
}
