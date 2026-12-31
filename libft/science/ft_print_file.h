/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PRINT_FILE_H
#define FT_PRINT_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_print.h"

#define FT_PRINT_ID_BYTES 32
#define FT_PRINT_NAME_BYTES 65

typedef struct ft_print_file_frame {
  int32_t frame_number;
  uint32_t source_line_number;
  ft_cmyd clicks;
  ft_tone tone;
  int32_t clockwise_rotation_degrees;
  bool has_own_paper;
  char own_paper_id_or_empty[FT_PRINT_ID_BYTES];
  char file_name_or_empty[FT_PRINT_NAME_BYTES];
} ft_print_file_frame;

typedef struct ft_print_file {
  char emulsion[FT_PRINT_ID_BYTES];
  char paper_id_or_empty[FT_PRINT_ID_BYTES];
  uint32_t frame_count;
  ft_print_file_frame frames[FT_MAX_FRAMES_PER_STRIP];
} ft_print_file;

void ft_init_print_file(ft_print_file* print_file, const char* emulsion_id);

int32_t ft_parse_print_file(const char* text, size_t text_length,
                            ft_print_file* print_file, ft_err* error);

size_t ft_format_print_file(const ft_print_file* print_file, char* text,
                            size_t text_capacity_bytes);

int32_t ft_set_print_paper(ft_print_file* print_file,
                           const char* paper_id_or_empty, ft_err* error);

const char* ft_get_print_frame_paper(const ft_print_file* print_file,
                                     int32_t frame);

int32_t ft_set_print_frame_paper(ft_print_file* print_file, int32_t frame,
                                 const char* paper_id_or_empty, ft_err* error);

ft_cmyd ft_get_print_clicks(const ft_print_file* print_file, int32_t frame);

int32_t ft_set_print_clicks(ft_print_file* print_file, int32_t frame,
                            ft_cmyd clicks, ft_err* error);

ft_tone ft_get_print_tone(const ft_print_file* print_file, int32_t frame);

int32_t ft_set_print_tone(ft_print_file* print_file, int32_t frame,
                          ft_tone tone, ft_err* error);

int32_t ft_get_print_clockwise_degrees(const ft_print_file* print_file,
                                       int32_t frame);

int32_t ft_set_print_rotation(ft_print_file* print_file, int32_t frame,
                              int32_t clockwise_degrees, ft_err* error);

int32_t ft_set_print_name(ft_print_file* print_file, int32_t frame,
                          const char* name_or_empty, ft_err* error);

#endif
