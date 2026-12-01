/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_jpeg.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIDE_PIXELS 65500
#define ICC_CHUNK_BYTES 65519
#define ICC_MAX_CHUNKS 255
#define ICC_NAME_BYTES 12
#define ICC_CHUNK_NUMBER_BYTES 2
#define SEGMENT_LENGTH_BYTES 2
#define OUTPUT_BUFFER_BYTES 4096
#define EXIF_IDENTIFIER_BYTES 6
#define TIFF_HEADER_BYTES 8
#define IFD_ENTRY_COUNT_BYTES 2
#define IFD_ENTRY_BYTES 12
#define NEXT_IFD_OFFSET_BYTES 4
#define EXIF_ONE_ENTRY_BYTES \
  (EXIF_IDENTIFIER_BYTES +   \
   TIFF_HEADER_BYTES +       \
   IFD_ENTRY_COUNT_BYTES +   \
   IFD_ENTRY_BYTES +         \
   NEXT_IFD_OFFSET_BYTES)
#define EXIF_TAG_ORIENTATION 0x0112
#define TIFF_SHORT 3
#define NO_NEXT_IFD 0
#define ORIENTATION_MAX 8
#define QUALITY_MIN 1
#define QUALITY_MAX 100

#define JFIF_VERSION_MAJOR 1
#define JFIF_VERSION_MINOR 1
#define JFIF_UNIT_NONE 0
#define JFIF_UNIT_DOTS_PER_INCH 1
#define JFIF_ASPECT_ONE_TO_ONE 1
#define JFIF_DENSITY_MAX 65535
#define JFIF_NO_THUMBNAIL_PIXELS 0
#define JFIF_SEGMENT_LENGTH 16

#define SAMPLE_PRECISION_BITS 8
#define COMPONENT_COUNT 3
#define SAMPLING_ONE_BY_ONE 0x11
#define DQT_SEGMENT_LENGTH 67
#define SOF0_SEGMENT_LENGTH 17
#define SOS_SEGMENT_LENGTH 12
#define DHT_SEGMENT_LENGTH_WITHOUT_SYMBOLS 19
#define SCAN_LUMINANCE_TABLES 0x00
#define SCAN_CHROMINANCE_TABLES 0x11
#define SPECTRAL_SELECTION_START 0
#define SPECTRAL_SELECTION_END 63
#define NO_SUCCESSIVE_APPROXIMATION 0
#define PAD_ONES 0x7F

enum {
  MARKER_SOI = 0xD8,
  MARKER_EOI = 0xD9,
  MARKER_APP0 = 0xE0,
  MARKER_APP1 = 0xE1,
  MARKER_APP2 = 0xE2,
  MARKER_COM = 0xFE,
  MARKER_DQT = 0xDB,
  MARKER_SOF0 = 0xC0,
  MARKER_DHT = 0xC4,
  MARKER_SOS = 0xDA
};

enum { COMPONENT_Y, COMPONENT_CB, COMPONENT_CR };
enum { TABLE_DC, TABLE_AC };
enum { TABLE_LUMINANCE, TABLE_CHROMINANCE };
#define SYMBOL_SIXTEEN_ZEROS 0xF0
#define SYMBOL_END_OF_BLOCK 0x00
#define LONGEST_ZERO_RUN_IN_ONE_SYMBOL 15

static const uint8_t NATURAL_INDEX_OF_ZIGZAG[64] = {
  0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
  35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
  58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

static const uint8_t ANNEX_K_QUANTISATION_NATURAL_ORDER[2][64] = {
  {16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
   14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
   18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
   49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99},
  {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
   24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
   99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
   99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99}};

static const uint8_t ANNEX_K3_CODE_COUNTS_BY_LENGTH[2][2][16] = {
  {{0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0},
   {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0}},
  {{0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d},
   {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77}}};
static const uint8_t ANNEX_K3_DC_SYMBOLS[12] = {0, 1, 2, 3, 4,  5,
                                                6, 7, 8, 9, 10, 11};
static const uint8_t ANNEX_K3_AC_SYMBOLS[2][162] = {
  {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13,
   0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42,
   0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a,
   0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35,
   0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a,
   0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67,
   0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84,
   0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98,
   0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3,
   0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
   0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1,
   0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4,
   0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa},
  {0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51,
   0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1,
   0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24,
   0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a,
   0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
   0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66,
   0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82,
   0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96,
   0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
   0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
   0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9,
   0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4,
   0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa}};

typedef struct output_buffer {
  uint8_t* bytes;
  size_t length;
  size_t capacity;
  ft_jpeg_sink sink;
  void* context;
  bool has_sink_failed;
  uint32_t pending_bits;
  uint32_t pending_bit_count;
} output_buffer;

typedef struct huffman_table {
  uint8_t code_count_by_bit_length[17];
  uint8_t symbols_shortest_code_first[256];
  uint16_t code_of_symbol[256];
  uint8_t code_bit_length_of_symbol[256];
} huffman_table;

typedef struct encoder {
  int32_t quantisation_natural_order[2][64];
  huffman_table huffman_tables[2][2];
} encoder;

static void flush_output(output_buffer* out) {
  if(out->has_sink_failed || out->length == 0) return;
  if(out->sink(out->context, out->bytes, out->length) != 0) {
    out->has_sink_failed = true;
  }
  out->length = 0;
}

static void append_bytes(output_buffer* out, const void* bytes, size_t length) {
  if(out->has_sink_failed) return;
  if(out->length + length > out->capacity) {
    flush_output(out);
    bool is_larger_than_the_buffer = length > out->capacity;
    if(is_larger_than_the_buffer) {
      if(out->has_sink_failed == false &&
         out->sink(out->context, bytes, length) != 0) {
        out->has_sink_failed = true;
      }
      return;
    }
  }
  memcpy(out->bytes + out->length, bytes, length);
  out->length += length;
}

static void append_byte(output_buffer* out, uint32_t value) {
  uint8_t byte = (uint8_t)value;
  append_bytes(out, &byte, 1);
}

static void append_big_endian16(output_buffer* out, uint32_t value) {
  append_byte(out, value >> 8);
  append_byte(out, value & 255);
}

static void append_big_endian32(output_buffer* out, uint32_t value) {
  append_big_endian16(out, value >> 16);
  append_big_endian16(out, value & 0xFFFF);
}

static void append_data_byte_stuffing_ff(output_buffer* out, uint32_t byte) {
  append_byte(out, byte);
  if(byte == 255) append_byte(out, 0);
}

static uint32_t get_low_bits(uint32_t value, uint32_t bit_count) {
  return value & ((1u << bit_count) - 1);
}

static void append_bits_most_significant_first(output_buffer* out,
                                               uint32_t value,
                                               uint32_t bit_count) {
  out->pending_bits =
    (out->pending_bits << bit_count) | get_low_bits(value, bit_count);
  out->pending_bit_count += bit_count;
  while(out->pending_bit_count >= 8) {
    uint32_t byte = (out->pending_bits >> (out->pending_bit_count - 8)) & 255;
    out->pending_bit_count -= 8;
    append_data_byte_stuffing_ff(out, byte);
  }
  out->pending_bits &= (1u << out->pending_bit_count) - 1;
}

static void build_quantisation_tables_as_jpeg_set_quality(encoder* state,
                                                          int32_t quality) {
  int32_t scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
  for(uint32_t table = 0; table < 2; table++) {
    for(uint32_t index = 0; index < 64; index++) {
      int64_t value =
        ((int64_t)ANNEX_K_QUANTISATION_NATURAL_ORDER[table][index] * scale +
         50) /
        100;
      if(value < 1) value = 1;
      if(value > 255) value = 255;
      state->quantisation_natural_order[table][index] = (int32_t)value;
    }
  }
}

#define CONSTANT_FRACTION_BITS 13
#define PASS1_EXTRA_BITS 2
#define FIX_0_298631336 2446
#define FIX_0_390180644 3196
#define FIX_0_541196100 4433
#define FIX_0_765366865 6270
#define FIX_0_899976223 7373
#define FIX_1_175875602 9633
#define FIX_1_501321110 12299
#define FIX_1_847759065 15137
#define FIX_1_961570560 16069
#define FIX_2_053119869 16819
#define FIX_2_562915447 20995
#define FIX_3_072711026 25172
#define ROUNDED_SHIFT_RIGHT(value, bits) \
  (((value) + (INT64_C(1) << ((bits) - 1))) >> (bits))
enum { PASS_ROWS, PASS_COLUMNS };

static void transform_block_as_jfdctint(int64_t* level_shifted_samples) {
  int64_t* data = level_shifted_samples;
  for(uint32_t pass = PASS_ROWS; pass <= PASS_COLUMNS; pass++) {
    for(uint32_t line = 0; line < 8; line++) {
      int64_t* p = pass == PASS_COLUMNS ? data + line : data + line * 8;
      uint32_t neighbour_distance = pass == PASS_COLUMNS ? 8 : 1;
      uint32_t stride = neighbour_distance;
      uint32_t shift = pass == PASS_COLUMNS
                         ? CONSTANT_FRACTION_BITS + PASS1_EXTRA_BITS
                         : CONSTANT_FRACTION_BITS - PASS1_EXTRA_BITS;
      int64_t t0 = p[0] + p[7 * stride];
      int64_t t7 = p[0] - p[7 * stride];
      int64_t t1 = p[stride] + p[6 * stride];
      int64_t t6 = p[stride] - p[6 * stride];
      int64_t t2 = p[2 * stride] + p[5 * stride];
      int64_t t5 = p[2 * stride] - p[5 * stride];
      int64_t t3 = p[3 * stride] + p[4 * stride];
      int64_t t4 = p[3 * stride] - p[4 * stride];
      int64_t t10 = t0 + t3;
      int64_t t13 = t0 - t3;
      int64_t t11 = t1 + t2;
      int64_t t12 = t1 - t2;
      if(pass == PASS_COLUMNS) {
        p[0] = ROUNDED_SHIFT_RIGHT(t10 + t11, PASS1_EXTRA_BITS);
        p[4 * stride] = ROUNDED_SHIFT_RIGHT(t10 - t11, PASS1_EXTRA_BITS);
      } else {
        p[0] = (t10 + t11) * (1 << PASS1_EXTRA_BITS);
        p[4 * stride] = (t10 - t11) * (1 << PASS1_EXTRA_BITS);
      }
      int64_t z1 = (t12 + t13) * FIX_0_541196100;
      p[2 * stride] = ROUNDED_SHIFT_RIGHT(z1 + t13 * FIX_0_765366865, shift);
      p[6 * stride] = ROUNDED_SHIFT_RIGHT(z1 - t12 * FIX_1_847759065, shift);
      z1 = t4 + t7;
      int64_t z2 = t5 + t6;
      int64_t z3 = t4 + t6;
      int64_t z4 = t5 + t7;
      int64_t z5 = (z3 + z4) * FIX_1_175875602;
      t4 *= FIX_0_298631336;
      t5 *= FIX_2_053119869;
      t6 *= FIX_3_072711026;
      t7 *= FIX_1_501321110;
      z1 *= -FIX_0_899976223;
      z2 *= -FIX_2_562915447;
      z3 *= -FIX_1_961570560;
      z4 *= -FIX_0_390180644;
      z3 += z5;
      z4 += z5;
      p[7 * stride] = ROUNDED_SHIFT_RIGHT(t4 + z1 + z3, shift);
      p[5 * stride] = ROUNDED_SHIFT_RIGHT(t5 + z2 + z4, shift);
      p[3 * stride] = ROUNDED_SHIFT_RIGHT(t6 + z2 + z3, shift);
      p[stride] = ROUNDED_SHIFT_RIGHT(t7 + z1 + z4, shift);
    }
  }
}

#define Y_FROM_RED 19595
#define Y_FROM_GREEN 38470
#define Y_FROM_BLUE 7471
#define CB_FROM_RED 11059
#define CB_FROM_GREEN 21709
#define CB_FROM_BLUE 32768
#define CR_FROM_RED 32768
#define CR_FROM_GREEN 27439
#define CR_FROM_BLUE 5329
#define COLOUR_FRACTION_BITS 16
#define ROUND_HALF 32768
#define ROUND_HALF_MINUS_EPSILON_SO_255_STAYS_255 32767
#define CHROMA_OFFSET (128 << 16)
#define LEVEL_SHIFT 128
#define DCT_OUTPUT_SCALE 8

static uint32_t get_column_repeating_last(uint32_t column, uint32_t width) {
  if(column >= width) return width - 1;
  return column;
}

static int32_t convert_to_ycbcr_component(uint32_t component, int32_t red,
                                          int32_t green, int32_t blue) {
  switch(component) {
    case COMPONENT_Y:
      return (Y_FROM_RED * red +
              Y_FROM_GREEN * green +
              Y_FROM_BLUE * blue +
              ROUND_HALF) >>
             COLOUR_FRACTION_BITS;
    case COMPONENT_CB:
      return (-CB_FROM_RED * red -
              CB_FROM_GREEN * green +
              CB_FROM_BLUE * blue +
              CHROMA_OFFSET +
              ROUND_HALF_MINUS_EPSILON_SO_255_STAYS_255) >>
             COLOUR_FRACTION_BITS;
    default:
      return (CR_FROM_RED * red -
              CR_FROM_GREEN * green -
              CR_FROM_BLUE * blue +
              CHROMA_OFFSET +
              ROUND_HALF_MINUS_EPSILON_SO_255_STAYS_255) >>
             COLOUR_FRACTION_BITS;
  }
}

static int32_t divide_rounding_half_away_from_zero(int64_t value,
                                                   int64_t divisor) {
  if(value < 0) return (int32_t)(-((-value + divisor / 2) / divisor));
  return (int32_t)((value + divisor / 2) / divisor);
}

static void encode_block(const encoder* state,
                         const uint8_t* const rows_edge_repeated[8],
                         uint32_t width, uint32_t block_x, uint32_t component,
                         int32_t coefficients_natural_order[64]) {
  int64_t data[64];
  const int32_t* quantisation =
    state->quantisation_natural_order[component == COMPONENT_Y
                                        ? TABLE_LUMINANCE
                                        : TABLE_CHROMINANCE];
  for(uint32_t y = 0; y < 8; y++) {
    for(uint32_t x = 0; x < 8; x++) {
      uint32_t column = get_column_repeating_last(block_x * 8 + x, width);
      const uint8_t* pixel = rows_edge_repeated[y] + column * 3;
      int32_t value =
        convert_to_ycbcr_component(component, pixel[0], pixel[1], pixel[2]);
      data[y * 8 + x] = value - LEVEL_SHIFT;
    }
  }
  transform_block_as_jfdctint(data);
  for(uint32_t index = 0; index < 64; index++) {
    int64_t divisor = (int64_t)quantisation[index] * DCT_OUTPUT_SCALE;
    coefficients_natural_order[index] =
      divide_rounding_half_away_from_zero(data[index], divisor);
  }
}

static uint32_t count_magnitude_bits(int32_t value) {
  uint32_t bit_count = 0;
  if(value < 0) value = -value;
  while(value != 0) {
    bit_count++;
    value >>= 1;
  }
  return bit_count;
}

static uint32_t get_additional_bits_ones_complement_if_negative(int32_t value) {
  return (uint32_t)(value < 0 ? value - 1 : value);
}

static uint32_t make_ac_symbol(uint32_t zero_run_in_high_nibble,
                               uint32_t bit_count_in_low_nibble) {
  return (zero_run_in_high_nibble << 4) + bit_count_in_low_nibble;
}

static void append_symbol(output_buffer* out, const huffman_table* table,
                          uint32_t symbol) {
  append_bits_most_significant_first(out, table->code_of_symbol[symbol],
                                     table->code_bit_length_of_symbol[symbol]);
}

static void code_block(const encoder* state, output_buffer* out,
                       const int32_t coefficients_natural_order[64],
                       uint32_t table, int32_t* component_previous_dc) {
  const huffman_table* dc_table = &state->huffman_tables[TABLE_DC][table];
  const huffman_table* ac_table = &state->huffman_tables[TABLE_AC][table];

  int32_t dc_difference =
    coefficients_natural_order[0] - *component_previous_dc;
  *component_previous_dc = coefficients_natural_order[0];
  uint32_t bit_count = count_magnitude_bits(dc_difference);
  append_symbol(out, dc_table, bit_count);
  if(bit_count > 0) {
    append_bits_most_significant_first(
      out, get_additional_bits_ones_complement_if_negative(dc_difference),
      bit_count);
  }

  uint32_t zero_run = 0;
  for(uint32_t position = 1; position < 64; position++) {
    int32_t value =
      coefficients_natural_order[NATURAL_INDEX_OF_ZIGZAG[position]];
    if(value == 0) {
      zero_run++;
      continue;
    }
    while(zero_run > LONGEST_ZERO_RUN_IN_ONE_SYMBOL) {
      append_symbol(out, ac_table, SYMBOL_SIXTEEN_ZEROS);
      zero_run -= 16;
    }
    bit_count = count_magnitude_bits(value);
    uint32_t symbol = make_ac_symbol(zero_run, bit_count);
    append_symbol(out, ac_table, symbol);
    append_bits_most_significant_first(
      out, get_additional_bits_ones_complement_if_negative(value), bit_count);
    zero_run = 0;
  }
  if(zero_run > 0) append_symbol(out, ac_table, SYMBOL_END_OF_BLOCK);
}

static void assign_canonical_codes(huffman_table* table) {
  uint32_t code = 0;
  uint32_t position = 0;
  for(uint32_t bits = 1; bits <= 16; bits++) {
    for(uint32_t index = 0; index < table->code_count_by_bit_length[bits];
        index++) {
      uint8_t symbol = table->symbols_shortest_code_first[position];
      table->code_of_symbol[symbol] = (uint16_t)code;
      table->code_bit_length_of_symbol[symbol] = (uint8_t)bits;
      code++;
      position++;
    }
    code <<= 1;
  }
}

static void append_marker_and_length(output_buffer* out, uint32_t marker,
                                     uint32_t segment_length) {
  append_byte(out, 0xFF);
  append_byte(out, marker);
  append_big_endian16(out, segment_length);
}

static void append_jfif(output_buffer* out, double ppi) {
  static const uint8_t JFIF[5] = {'J', 'F', 'I', 'F', 0};
  append_marker_and_length(out, MARKER_APP0, JFIF_SEGMENT_LENGTH);
  append_bytes(out, JFIF, 5);
  append_byte(out, JFIF_VERSION_MAJOR);
  append_byte(out, JFIF_VERSION_MINOR);
  if(ppi > 0) {
    int64_t density = (int64_t)(ppi + 0.5);
    if(density < 1) density = 1;
    if(density > JFIF_DENSITY_MAX) density = JFIF_DENSITY_MAX;
    append_byte(out, JFIF_UNIT_DOTS_PER_INCH);
    append_big_endian16(out, (uint32_t)density);
    append_big_endian16(out, (uint32_t)density);
  } else {
    append_byte(out, JFIF_UNIT_NONE);
    append_big_endian16(out, JFIF_ASPECT_ONE_TO_ONE);
    append_big_endian16(out, JFIF_ASPECT_ONE_TO_ONE);
  }
  append_byte(out, JFIF_NO_THUMBNAIL_PIXELS);
  append_byte(out, JFIF_NO_THUMBNAIL_PIXELS);
}

static void append_icc_profile_in_numbered_chunks(output_buffer* out,
                                                  const uint8_t* profile,
                                                  size_t profile_length) {
  static const uint8_t ICC_NAME[ICC_NAME_BYTES] = "ICC_PROFILE";
  size_t chunk_count = (profile_length + ICC_CHUNK_BYTES - 1) / ICC_CHUNK_BYTES;
  size_t offset = 0;
  for(uint32_t chunk = 1; offset < profile_length; chunk++) {
    size_t length_at_most_chunk = profile_length - offset;
    if(length_at_most_chunk > ICC_CHUNK_BYTES) {
      length_at_most_chunk = ICC_CHUNK_BYTES;
    }
    append_marker_and_length(out, MARKER_APP2,
                             (uint32_t)(length_at_most_chunk +
                                        SEGMENT_LENGTH_BYTES +
                                        ICC_NAME_BYTES +
                                        ICC_CHUNK_NUMBER_BYTES));
    append_bytes(out, ICC_NAME, ICC_NAME_BYTES);
    append_byte(out, chunk);
    append_byte(out, (uint32_t)chunk_count);
    append_bytes(out, profile + offset, length_at_most_chunk);
    offset += length_at_most_chunk;
  }
}

static void build_annex_k3_huffman_tables(encoder* state) {
  for(uint32_t kind = 0; kind < 2; kind++) {
    for(uint32_t table = 0; table < 2; table++) {
      huffman_table* huffman = &state->huffman_tables[kind][table];
      uint32_t value_count = 0;
      memset(huffman, 0, sizeof *huffman);
      for(uint32_t bits = 1; bits <= 16; bits++) {
        huffman->code_count_by_bit_length[bits] =
          ANNEX_K3_CODE_COUNTS_BY_LENGTH[kind][table][bits - 1];
        value_count += huffman->code_count_by_bit_length[bits];
      }
      const uint8_t* values =
        kind == TABLE_DC ? ANNEX_K3_DC_SYMBOLS : ANNEX_K3_AC_SYMBOLS[table];
      memcpy(huffman->symbols_shortest_code_first, values, value_count);
      assign_canonical_codes(huffman);
    }
  }
}

static void append_exif_with_orientation_only(output_buffer* out,
                                              uint32_t orientation) {
  static const uint8_t EXIF_IDENTIFIER[EXIF_IDENTIFIER_BYTES] = {'E', 'x', 'i',
                                                                 'f', 0,   0};
  static const uint8_t TIFF_BIG_ENDIAN_HEADER_IFD0_AT_8[TIFF_HEADER_BYTES] = {
    'M', 'M', 0, 42, 0, 0, 0, TIFF_HEADER_BYTES};
  const uint32_t ifd0_entry_count = 1;
  const uint32_t orientation_value_count = 1;
  const uint32_t short_value_padding = 0;
  append_marker_and_length(out, MARKER_APP1,
                           EXIF_ONE_ENTRY_BYTES + SEGMENT_LENGTH_BYTES);
  append_bytes(out, EXIF_IDENTIFIER, sizeof EXIF_IDENTIFIER);
  append_bytes(out, TIFF_BIG_ENDIAN_HEADER_IFD0_AT_8,
               sizeof TIFF_BIG_ENDIAN_HEADER_IFD0_AT_8);
  append_big_endian16(out, ifd0_entry_count);
  append_big_endian16(out, EXIF_TAG_ORIENTATION);
  append_big_endian16(out, TIFF_SHORT);
  append_big_endian32(out, orientation_value_count);
  append_big_endian16(out, orientation);
  append_big_endian16(out, short_value_padding);
  append_big_endian32(out, NO_NEXT_IFD);
}

static void append_comment(output_buffer* out, const char* comment) {
  size_t length_checked_by_the_caller = strlen(comment);
  append_marker_and_length(
    out, MARKER_COM,
    (uint32_t)(length_checked_by_the_caller + SEGMENT_LENGTH_BYTES));
  append_bytes(out, comment, length_checked_by_the_caller);
}

static void append_quantisation_tables_in_zigzag_order(const encoder* state,
                                                       output_buffer* out) {
  for(uint32_t table = 0; table < 2; table++) {
    append_marker_and_length(out, MARKER_DQT, DQT_SEGMENT_LENGTH);
    append_byte(out, table);
    for(uint32_t index = 0; index < 64; index++) {
      append_byte(
        out,
        (uint32_t)state
          ->quantisation_natural_order[table][NATURAL_INDEX_OF_ZIGZAG[index]]);
    }
  }
}

static uint32_t get_quantisation_table(uint32_t component) {
  return component == COMPONENT_Y ? TABLE_LUMINANCE : TABLE_CHROMINANCE;
}

static void append_frame_header_444(output_buffer* out, uint32_t width,
                                    uint32_t height) {
  append_marker_and_length(out, MARKER_SOF0, SOF0_SEGMENT_LENGTH);
  append_byte(out, SAMPLE_PRECISION_BITS);
  append_big_endian16(out, height);
  append_big_endian16(out, width);
  append_byte(out, COMPONENT_COUNT);
  for(uint32_t component = 0; component < COMPONENT_COUNT; component++) {
    uint32_t component_id = component + 1;
    append_byte(out, component_id);
    append_byte(out, SAMPLING_ONE_BY_ONE);
    append_byte(out, get_quantisation_table(component));
  }
}

static void append_huffman_tables_dc0_ac0_dc1_ac1(const encoder* state,
                                                  output_buffer* out) {
  for(uint32_t table = 0; table < 2; table++) {
    for(uint32_t kind = 0; kind < 2; kind++) {
      const huffman_table* huffman = &state->huffman_tables[kind][table];
      uint32_t value_count = 0;
      for(uint32_t bits = 1; bits <= 16; bits++) {
        value_count += huffman->code_count_by_bit_length[bits];
      }
      append_marker_and_length(
        out, MARKER_DHT, DHT_SEGMENT_LENGTH_WITHOUT_SYMBOLS + value_count);
      uint32_t class_and_table = (kind << 4) | table;
      append_byte(out, class_and_table);
      append_bytes(out, huffman->code_count_by_bit_length + 1, 16);
      append_bytes(out, huffman->symbols_shortest_code_first, value_count);
    }
  }
}

static void append_scan_header(output_buffer* out) {
  append_marker_and_length(out, MARKER_SOS, SOS_SEGMENT_LENGTH);
  append_byte(out, COMPONENT_COUNT);
  for(uint32_t component = 0; component < COMPONENT_COUNT; component++) {
    uint32_t component_id = component + 1;
    append_byte(out, component_id);
    append_byte(out, component == COMPONENT_Y ? SCAN_LUMINANCE_TABLES
                                              : SCAN_CHROMINANCE_TABLES);
  }
  append_byte(out, SPECTRAL_SELECTION_START);
  append_byte(out, SPECTRAL_SELECTION_END);
  append_byte(out, NO_SUCCESSIVE_APPROXIMATION);
}

static void append_headers(const encoder* state, output_buffer* out,
                           uint32_t width, uint32_t height,
                           const ft_jpeg_settings* settings) {
  const char* comment = settings->comment;
  append_byte(out, 0xFF);
  append_byte(out, MARKER_SOI);
  append_jfif(out, settings->ppi);
  if(settings->orientation > 0) {
    append_exif_with_orientation_only(out, settings->orientation);
  }
  if(settings->icc_profile != NULL && settings->icc_profile_length > 0) {
    append_icc_profile_in_numbered_chunks(out, settings->icc_profile,
                                          settings->icc_profile_length);
  }
  if(comment != NULL && comment[0] != '\0') append_comment(out, comment);
  append_quantisation_tables_in_zigzag_order(state, out);
  append_frame_header_444(out, width, height);
  append_huffman_tables_dc0_ac0_dc1_ac1(state, out);
  append_scan_header(out);
}

static void encode_block_row(const encoder* state, output_buffer* out,
                             const uint8_t* const rows_edge_repeated[8],
                             uint32_t width,
                             int32_t previous_dc_by_component[3]) {
  uint32_t blocks_across = (width + 7) / 8;
  int32_t coefficients[64];
  for(uint32_t block_x = 0; block_x < blocks_across; block_x++) {
    for(uint32_t component = 0; component < COMPONENT_COUNT; component++) {
      encode_block(state, rows_edge_repeated, width, block_x, component,
                   coefficients);
      code_block(state, out, coefficients, get_quantisation_table(component),
                 &previous_dc_by_component[component]);
    }
  }
}

static void append_end_of_image_padding_with_ones(output_buffer* out) {
  if(out->pending_bit_count > 0) {
    append_bits_most_significant_first(out, PAD_ONES,
                                       8 - out->pending_bit_count);
  }
  append_byte(out, 0xFF);
  append_byte(out, MARKER_EOI);
}

static int32_t check_settings(uint32_t width, uint32_t height,
                              const ft_jpeg_settings* settings, ft_err* error) {
  if(width < 1 ||
     height < 1 ||
     width > MAX_SIDE_PIXELS ||
     height > MAX_SIDE_PIXELS) {
    return ft_fail(error, "jpeg: bad size %ux%u", (unsigned)width,
                   (unsigned)height);
  }
  if(settings->quality < QUALITY_MIN || settings->quality > QUALITY_MAX) {
    return ft_fail(error, "jpeg: quality %d (1..100)", (int)settings->quality);
  }
  if(settings->icc_profile != NULL &&
     settings->icc_profile_length > (size_t)ICC_CHUNK_BYTES * ICC_MAX_CHUNKS) {
    return ft_fail(error, "jpeg: ICC profile too large");
  }
  if(settings->comment != NULL &&
     strlen(settings->comment) > FT_JPEG_COMMENT_MAX_BYTES) {
    return ft_fail(error, "jpeg: comment too long");
  }
  if(settings->orientation > ORIENTATION_MAX) {
    return ft_fail(error, "jpeg: orientation %u (0, 1..8)",
                   (unsigned)settings->orientation);
  }
  return 0;
}

void ft_init_jpeg_settings(ft_jpeg_settings* settings) {
  memset(settings, 0, sizeof *settings);
  settings->quality = FT_JPEG_EXPORT_QUALITY;
}

struct ft_jpeg_stream {
  encoder state;
  output_buffer out;
  uint32_t width;
  uint32_t height;
  uint32_t rows_pushed;
  uint32_t rows_in_band;
  uint8_t* block_row_band;
  int32_t previous_dc_by_component[3];
  bool is_failed;
  bool is_ended;
};

void ft_free_jpeg_stream(ft_jpeg_stream* stream) {
  if(stream == NULL) return;
  free(stream->block_row_band);
  free(stream->out.bytes);
  free(stream);
}

int32_t ft_begin_jpeg_stream(uint32_t width, uint32_t height,
                             const ft_jpeg_settings* settings,
                             ft_jpeg_sink sink, void* context,
                             ft_jpeg_stream** stream, ft_err* error) {
  *stream = NULL;
  if(check_settings(width, height, settings, error) != 0) return -1;
  if(sink == NULL) return ft_fail(error, "jpeg: a stream needs a sink");
  ft_jpeg_stream* made = calloc(1, sizeof *made);
  if(made == NULL) return ft_fail(error, "jpeg: out of memory");
  made->block_row_band = malloc((size_t)width * 8 * 3);
  made->out.bytes = malloc(OUTPUT_BUFFER_BYTES);
  if(made->block_row_band == NULL || made->out.bytes == NULL) {
    ft_free_jpeg_stream(made);
    return ft_fail(error, "jpeg: out of memory");
  }
  made->out.capacity = OUTPUT_BUFFER_BYTES;
  made->out.sink = sink;
  made->out.context = context;
  made->width = width;
  made->height = height;
  build_quantisation_tables_as_jpeg_set_quality(&made->state,
                                                settings->quality);
  build_annex_k3_huffman_tables(&made->state);
  append_headers(&made->state, &made->out, width, height, settings);
  flush_output(&made->out);
  if(made->out.has_sink_failed) {
    ft_free_jpeg_stream(made);
    return ft_fail(error, "jpeg: the sink failed");
  }
  *stream = made;
  return 0;
}

static void encode_band_repeating_its_last_row(ft_jpeg_stream* stream) {
  const uint8_t* rows[8];
  for(uint32_t y = 0; y < 8; y++) {
    uint32_t row = y < stream->rows_in_band ? y : stream->rows_in_band - 1;
    rows[y] = stream->block_row_band + (size_t)row * stream->width * 3;
  }
  encode_block_row(&stream->state, &stream->out, rows, stream->width,
                   stream->previous_dc_by_component);
  stream->rows_in_band = 0;
}

int32_t ft_push_jpeg_rows(ft_jpeg_stream* stream, const uint8_t* rows,
                          uint32_t row_count, ft_err* error) {
  size_t row_bytes = (size_t)stream->width * 3;
  if(stream->is_failed || stream->is_ended) {
    return ft_fail(error, "jpeg: the stream is over");
  }
  if(row_count > stream->height - stream->rows_pushed) {
    return ft_fail(error, "jpeg: %u rows past the image's %u",
                   (unsigned)(stream->rows_pushed + row_count),
                   (unsigned)stream->height);
  }
  for(uint32_t index = 0; index < row_count; index++) {
    memcpy(stream->block_row_band + stream->rows_in_band * row_bytes,
           rows + index * row_bytes, row_bytes);
    stream->rows_in_band++;
    stream->rows_pushed++;
    if(stream->rows_in_band == 8) encode_band_repeating_its_last_row(stream);
  }
  flush_output(&stream->out);
  if(stream->out.has_sink_failed) {
    stream->is_failed = true;
    return ft_fail(error, "jpeg: the sink failed");
  }
  return 0;
}

int32_t ft_end_jpeg_stream(ft_jpeg_stream* stream, ft_err* error) {
  if(stream->is_failed || stream->is_ended) {
    return ft_fail(error, "jpeg: the stream is over");
  }
  if(stream->rows_pushed != stream->height) {
    return ft_fail(error, "jpeg: %u of %u rows", (unsigned)stream->rows_pushed,
                   (unsigned)stream->height);
  }
  stream->is_ended = true;
  if(stream->rows_in_band > 0) encode_band_repeating_its_last_row(stream);
  append_end_of_image_padding_with_ones(&stream->out);
  flush_output(&stream->out);
  if(stream->out.has_sink_failed) {
    stream->is_failed = true;
    return ft_fail(error, "jpeg: the sink failed");
  }
  return 0;
}
