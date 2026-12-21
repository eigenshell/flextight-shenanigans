/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_HOLDER_CODE_H
#define FT_HOLDER_CODE_H

#include <stdbool.h>
#include <stdint.h>

#define FT_HOLDER_CODE_CELLS 33
#define FT_HOLDER_CODE_BITS 15
#define FT_HOLDER_CODE_CELL_MM 0.8

#define FT_HOLDER_CODE_PREVIEW_EARLIER_STEPS 12000
#define FT_HOLDER_CODE_PREVIEW_EXTRA_LINES 658

#define FT_HOLDER_CODE_MIN_AGREEING_LINES 8

typedef enum ft_holder_code_outcome {
  FT_HOLDER_CODE_NOT_TRIED = 0,
  FT_HOLDER_CODE_FOUND,
  FT_HOLDER_CODE_TOO_FEW_LINES,
  FT_HOLDER_CODE_CONFLICT
} ft_holder_code_outcome;

typedef struct ft_holder_code_votes {
  uint16_t first_code;
  uint32_t matching_lines;
  uint32_t other_lines;
} ft_holder_code_votes;

bool ft_read_holder_code_line(const uint16_t* green_counts,
                              const uint16_t* dark_counts,
                              const uint16_t* white_counts,
                              uint32_t pixel_count, double ppi, uint16_t* code);

void ft_count_holder_code_line(ft_holder_code_votes* votes, bool line_has_code,
                               uint16_t code);

ft_holder_code_outcome ft_get_holder_code_outcome(
  const ft_holder_code_votes* votes, uint16_t* code);

const char* ft_find_holder_id_by_code(uint16_t code);

const char* ft_get_holder_code_pair_at(uint32_t index, uint16_t* code);

const char* ft_find_flexcolor_holder_name(uint16_t code);

int64_t ft_get_holder_code_lead_lines(double ppi);

int32_t ft_extend_preview_for_holder_code(uint8_t* scan_descriptor,
                                          uint8_t* end_descriptor);

#define FT_HOLDER_AUTO "auto"
#define FT_HOLDER_CODE_TEXT_BYTES 8
#define FT_HOLDER_TYPE_MAX 32
#define FT_HOLDER_NOTE_MAX 200

void ft_format_holder_code(ft_holder_code_outcome outcome, uint16_t code,
                           char text[FT_HOLDER_CODE_TEXT_BYTES]);

bool ft_parse_holder_code(const char* text, ft_holder_code_outcome* outcome,
                          uint16_t* code);

typedef struct ft_holder_decision {
  char type_or_empty_until_picked[FT_HOLDER_TYPE_MAX];
  char code[FT_HOLDER_CODE_TEXT_BYTES];
  char note[FT_HOLDER_NOTE_MAX];
} ft_holder_decision;

void ft_decide_holder(const char* picked_holder_type,
                      ft_holder_code_outcome outcome, uint16_t code,
                      ft_holder_decision* decision);

#endif
