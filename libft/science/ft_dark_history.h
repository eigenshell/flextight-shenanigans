/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DARK_HISTORY_H
#define FT_DARK_HISTORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_faulty_list.h"
#include "ft_faulty_pixels.h"
#include "ft_geom.h"

#define FT_DARK_CHANNELS 3
#define FT_DARK_HISTORY_BYTES_MAX 16364
#define FT_DARK_LEVEL_UNKNOWN INT16_MIN
#define FT_DARK_JUMPERS_MAX 128
#define FT_DARK_JUMPS_TO_SUGGEST 2
#define FT_DARK_LEVEL_CHANGE_OF_A_JUMP 10
#define FT_DARK_DAY_UNKNOWN 0

typedef struct ft_dark_scan {
  uint32_t boot;
  uint32_t task;
  uint32_t crop_or_0_for_the_window;
} ft_dark_scan;

typedef struct ft_dark_lines {
  ft_dark_scan scan;
  ft_faulty_pixels scanners_own;
  ft_faulty_pixels repaired_in_the_scan;
  bool has_levels;
  bool is_stock_line_time;
  uint16_t day_since_1970_or_0;
  float above_neighbours[FT_DARK_CHANNELS][FT_CCD_PIXELS_READ];
  float flicker_size_or_0[FT_DARK_CHANNELS][FT_CCD_PIXELS_READ];
} ft_dark_lines;

typedef struct ft_dark_workspace {
  float levels[FT_CCD_PIXELS_READ];
  float noise[FT_CCD_PIXELS_READ];
  float reordered[FT_CCD_PIXELS_READ];
} ft_dark_workspace;

typedef struct ft_dark_jumper {
  uint8_t channel;
  uint8_t jumps;
  uint16_t window_pixel;
  uint16_t largest_jump;
  uint16_t last_day_since_1970_or_0;
} ft_dark_jumper;

typedef struct ft_dark_history {
  char scanner_id_or_zeros[FT_SCANNER_ID_BYTES + 1];
  ft_dark_scan last_scan_with_a_jump;
  ft_faulty_pixels scanners_own;
  uint32_t jumper_count;
  ft_dark_jumper jumpers[FT_DARK_JUMPERS_MAX];
  int16_t settled_level[FT_DARK_CHANNELS][FT_CCD_PIXELS_READ];
} ft_dark_history;

typedef struct ft_suggested_pixel {
  int32_t ccd_pixel;
  uint8_t channel_bits;
  uint8_t jumps;
  uint16_t largest_jump;
  uint16_t last_day_since_1970_or_0;
} ft_suggested_pixel;

typedef struct ft_suggested_pixels {
  uint32_t count;
  ft_suggested_pixel pixels[FT_DARK_JUMPERS_MAX];
} ft_suggested_pixels;

void ft_begin_dark_history(ft_dark_history* history, const char* scanner_id);

bool ft_is_dark_history(const uint8_t* bytes, size_t length);

int32_t ft_read_dark_history(ft_dark_history* history_out, const uint8_t* bytes,
                             size_t length, ft_err* error);

int32_t ft_write_dark_history(const ft_dark_history* history,
                              uint8_t bytes_out[FT_DARK_HISTORY_BYTES_MAX],
                              size_t* length_out, ft_err* error);

int32_t ft_measure_dark_lines(ft_dark_lines* dark, ft_dark_workspace* workspace,
                              const uint16_t* calibration, uint32_t lines,
                              uint32_t pixels, uint32_t window_first_pixel,
                              ft_err* error);

bool ft_remember_dark_lines(ft_dark_history* history, const ft_dark_lines* dark,
                            ft_dark_workspace* workspace,
                            const ft_faulty_list* listed);

void ft_suggest_faulty_pixels(const ft_dark_history* history,
                              const ft_faulty_list* listed,
                              ft_suggested_pixels* suggested_out);

#endif
