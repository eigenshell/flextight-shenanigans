/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_JPEG_BLOCKS_H
#define FT_JPEG_BLOCKS_H

#include <stddef.h>
#include <stdint.h>

#define FT_JPEG_BLOCK_SIDE 8
#define FT_JPEG_BLOCK_COEFFICIENTS 64
#define FT_JPEG_COMPONENTS 3
#define FT_JPEG_BAND_BLOCK_ROWS 16
#define FT_JPEG_SYMBOL_SIXTEEN_ZEROS 0xF0
#define FT_JPEG_SYMBOL_END_OF_BLOCK 0x00
#define FT_JPEG_SYMBOLS 256

enum {
  FT_JPEG_TABLE_LUMINANCE,
  FT_JPEG_TABLE_CHROMINANCE,
  FT_JPEG_TABLE_COUNT
};
enum { FT_JPEG_COMPONENT_Y, FT_JPEG_COMPONENT_CB, FT_JPEG_COMPONENT_CR };

static const uint8_t FT_JPEG_NATURAL_INDEX_OF_ZIGZAG[64] = {
  0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
  35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
  58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

typedef struct ft_jpeg_block_tables {
  int32_t quantisation_natural_order[FT_JPEG_TABLE_COUNT][64];
  uint32_t ac_code_bits_by_symbol[FT_JPEG_TABLE_COUNT][FT_JPEG_SYMBOLS];
} ft_jpeg_block_tables;

static inline uint32_t ft_count_jpeg_magnitude_bits(int32_t value) {
  uint32_t magnitude = (uint32_t)(value < 0 ? -value : value);
  if(magnitude == 0) return 0;
  return 32 - (uint32_t)__builtin_clz(magnitude);
}

static inline uint32_t ft_make_jpeg_ac_symbol(
  uint32_t zero_run_in_high_nibble, uint32_t bit_count_in_low_nibble) {
  return (zero_run_in_high_nibble << 4) + bit_count_in_low_nibble;
}

static inline uint32_t ft_get_jpeg_table_of_component(uint32_t component) {
  return component == FT_JPEG_COMPONENT_Y ? FT_JPEG_TABLE_LUMINANCE
                                          : FT_JPEG_TABLE_CHROMINANCE;
}

void ft_quantise_jpeg_blocks(const uint8_t* rgb_rows_bottom_row_repeated,
                             uint32_t width, uint32_t block_rows,
                             const ft_jpeg_block_tables* tables,
                             int16_t* coefficients_by_block_then_component);

#endif
