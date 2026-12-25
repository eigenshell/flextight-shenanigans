/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FAULTY_PIXELS_H
#define FT_FAULTY_PIXELS_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define FT_FAULTY_PIXELS_PER_CHANNEL_MAX 64
#define FT_FAULTY_TABLE_PIXEL_AT_WINDOW_X_0 143

typedef struct ft_faulty_pixels {
  int32_t ccd_pixels[3][FT_FAULTY_PIXELS_PER_CHANNEL_MAX];
  uint32_t count_per_channel[3];
} ft_faulty_pixels;

uint32_t ft_parse_faulty_pixels(const char* faul_pixs_text,
                                size_t text_length_bytes,
                                ft_faulty_pixels* faulty_out);

uint32_t ft_count_faulty_pixels_without_room(const char* faul_pixs_text,
                                             size_t text_length_bytes);

uint32_t ft_parse_scanners_own_faulty_pixels(const char* faul_pixs_text,
                                             size_t text_length_bytes,
                                             ft_faulty_pixels* faulty_out);

#define FT_DEFECT_MAP_ENTRIES_MAX 64

#define FT_DEFECT_RED 1
#define FT_DEFECT_GREEN 2
#define FT_DEFECT_BLUE 4
#define FT_DEFECT_ALL 7

typedef struct ft_defects {
  uint32_t count;
  int32_t ccd_pixel[FT_DEFECT_MAP_ENTRIES_MAX];
  uint8_t channel_bits[FT_DEFECT_MAP_ENTRIES_MAX];
} ft_defects;

int32_t ft_parse_defects(const char* text, size_t text_length_bytes,
                         ft_defects* defects_out, ft_err* error);

#define FT_FAULTY_TABLE_LONGEST_ENTRY "65535\t+999\tadded\n"
#define FT_FAULTY_TABLE_GROWS_AT_MOST_BYTES         \
  (sizeof "\nFaul Pixs\n100\t0\n100\t0\n100\t0\n" + \
   3 *                                              \
     FT_FAULTY_PIXELS_PER_CHANNEL_MAX *             \
     (sizeof FT_FAULTY_TABLE_LONGEST_ENTRY - 1))

uint32_t ft_add_defects_to_faulty_table(
  const char* faul_pixs_text_or_null, size_t text_length_bytes,
  const ft_defects* defects,
  char* table_out_with_room_for_the_text_and_its_growth,
  size_t* table_length_out);

#endif
