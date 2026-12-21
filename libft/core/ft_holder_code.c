/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_holder_code.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_holder.h"
#include "ft_preview.h"
#include "ft_text.h"

#define MM_PER_INCH 25.4
#define FLEXCOLOR_MIN_SLOT_PIXELS 3
#define SPAN_TOLERANCE_FRACTION 0.04
#define FLEXCOLOR_CELL_PIXELS_PER_RUN_PIXEL 7
#define MAX_SLOTS 64
#define TOO_MANY_SLOTS (-1)

typedef enum pixel_kind { PIXEL_OPEN, PIXEL_CLOSED, PIXEL_UNSURE } pixel_kind;

typedef struct code_line {
  const uint16_t* green_counts;
  const uint16_t* dark_counts;
  const uint16_t* white_counts;
  uint32_t pixel_count;
} code_line;

typedef struct slot {
  uint32_t first, last;
} slot;

static bool is_above_fraction(int32_t level, int32_t full, int32_t numerator,
                              int32_t denominator) {
  return denominator * level > numerator * full;
}

static bool is_below_fraction(int32_t level, int32_t full, int32_t numerator,
                              int32_t denominator) {
  return denominator * level < numerator * full;
}

static pixel_kind classify_pixel_at_flexcolor_levels(const code_line* line,
                                                     uint32_t pixel) {
  int32_t dark = line->dark_counts[pixel];
  int32_t full = (int32_t)line->white_counts[pixel] - dark;
  int32_t level = (int32_t)line->green_counts[pixel] - dark;
  if(full <= 0) return PIXEL_UNSURE;
  if(is_above_fraction(level, full, 3, 4)) return PIXEL_OPEN;
  if(is_below_fraction(level, full, 3, 8)) return PIXEL_CLOSED;
  return PIXEL_UNSURE;
}

static void keep_flexcolor_inner_cell_pixels(uint32_t* first, uint32_t* last,
                                             uint32_t pixel_count) {
  (*first)++;
  if(*last >= pixel_count) *last = pixel_count - 1;
  if(*last > *first) (*last)--;
}

static uint16_t shift_in_lowest_bit(uint16_t value, bool bit) {
  return (uint16_t)((value << 1) | (bit ? 1 : 0));
}

static int32_t find_slots(const code_line* line, slot slots[MAX_SLOTS]) {
  int32_t count = 0;
  uint32_t pixel = 0;
  while(pixel < line->pixel_count) {
    if(classify_pixel_at_flexcolor_levels(line, pixel) != PIXEL_OPEN) {
      pixel++;
      continue;
    }
    uint32_t first = pixel;
    while(pixel < line->pixel_count &&
          classify_pixel_at_flexcolor_levels(line, pixel) == PIXEL_OPEN) {
      pixel++;
    }
    if(pixel - first < FLEXCOLOR_MIN_SLOT_PIXELS) continue;
    if(count == MAX_SLOTS) return TOO_MANY_SLOTS;
    slots[count].first = first;
    slots[count].last = pixel - 1;
    count++;
  }
  return count;
}

static bool has_run(const code_line* line, uint32_t first, uint32_t last,
                    pixel_kind kind, uint32_t min_run_pixels) {
  uint32_t run = 0;
  for(uint32_t pixel = first; pixel <= last; pixel++) {
    if(classify_pixel_at_flexcolor_levels(line, pixel) == kind) {
      run++;
      if(run >= min_run_pixels) return true;
    } else {
      run = 0;
    }
  }
  return false;
}

static bool read_cells(const code_line* line, double start_centre,
                       double stop_centre, uint16_t* code) {
  const uint32_t cells_between_centres = FT_HOLDER_CODE_CELLS - 1;
  double cell_pixels = (stop_centre - start_centre) / cells_between_centres;
  double origin = start_centre - cell_pixels / 2;
  double end = origin + cell_pixels * FT_HOLDER_CODE_CELLS;
  if(origin < 0 || end > (double)line->pixel_count) return false;
  uint32_t run_pixels =
    (uint32_t)(cell_pixels / FLEXCOLOR_CELL_PIXELS_PER_RUN_PIXEL);
  if(run_pixels < 1) run_pixels = 1;
  uint16_t value = 0;
  for(uint32_t cell = 0; cell < FT_HOLDER_CODE_CELLS; cell++) {
    uint32_t first = (uint32_t)(origin + cell_pixels * cell);
    uint32_t last = (uint32_t)(origin + cell_pixels * (cell + 1));
    keep_flexcolor_inner_cell_pixels(&first, &last, line->pixel_count);
    bool is_open = has_run(line, first, last, PIXEL_OPEN, run_pixels);
    bool is_closed = has_run(line, first, last, PIXEL_CLOSED, run_pixels);
    if(is_open == is_closed) return false;
    bool is_fixed_open = cell == 0 || cell == FT_HOLDER_CODE_CELLS - 1;
    bool is_fixed_closed = cell % 2 == 1;
    if(is_fixed_open && is_open == false) return false;
    if(is_fixed_closed && is_open) return false;
    if(is_fixed_open || is_fixed_closed) continue;
    value = shift_in_lowest_bit(value, is_open);
  }
  if(value == 0) return false;
  *code = value;
  return true;
}

bool ft_read_holder_code_line(const uint16_t* green_counts,
                              const uint16_t* dark_counts,
                              const uint16_t* white_counts,
                              uint32_t pixel_count, double ppi,
                              uint16_t* code) {
  if(green_counts == NULL ||
     dark_counts == NULL ||
     white_counts == NULL ||
     ppi <= 0) {
    return false;
  }
  code_line line;
  line.green_counts = green_counts;
  line.dark_counts = dark_counts;
  line.white_counts = white_counts;
  line.pixel_count = pixel_count;
  slot slots[MAX_SLOTS];
  int32_t slot_count = find_slots(&line, slots);
  double span_pixels =
    FT_HOLDER_CODE_CELL_MM * ppi / MM_PER_INCH * (FT_HOLDER_CODE_CELLS - 1);
  for(int32_t start = 0; start < slot_count; start++) {
    double start_centre = (slots[start].first + slots[start].last) / 2.0;
    for(int32_t stop = start + 1; stop < slot_count; stop++) {
      double stop_centre = (slots[stop].first + slots[stop].last) / 2.0;
      double distance = stop_centre - start_centre;
      if(distance > span_pixels * (1 + SPAN_TOLERANCE_FRACTION)) break;
      if(distance < span_pixels * (1 - SPAN_TOLERANCE_FRACTION)) continue;
      if(read_cells(&line, start_centre, stop_centre, code)) return true;
    }
  }
  return false;
}

void ft_count_holder_code_line(ft_holder_code_votes* votes, bool line_has_code,
                               uint16_t code) {
  if(line_has_code == false) return;
  if(votes->matching_lines == 0 && votes->other_lines == 0) {
    votes->first_code = code;
  }
  if(code == votes->first_code) {
    votes->matching_lines++;
  } else {
    votes->other_lines++;
  }
}

ft_holder_code_outcome ft_get_holder_code_outcome(
  const ft_holder_code_votes* votes, uint16_t* code) {
  if(votes->other_lines > 0) return FT_HOLDER_CODE_CONFLICT;
  if(votes->matching_lines < FT_HOLDER_CODE_MIN_AGREEING_LINES) {
    return FT_HOLDER_CODE_TOO_FEW_LINES;
  }
  *code = votes->first_code;
  return FT_HOLDER_CODE_FOUND;
}

typedef struct flexcolor_holder {
  uint16_t code;
  const char* name;
} flexcolor_holder;

static const flexcolor_holder FLEXCOLOR_4_8_STD_HOLDER_TABLE[] = {
  {0x7601, "24x36 / 36x24"}, {0x7602, "4x5"},
  {0x7603, "60x70"},         {0x7604, "60x60x2"},
  {0x7605, "24x36 / 36x24"}, {0x7606, "60x70 / 60x45"},
  {0x7607, "60x60x2"},       {0x7608, "A4 reflective"},
  {0x7609, "60x60 / 60x45"}, {0x760A, "60x60 / 60x45"},
  {0x7701, "60x90"},         {0x7702, "60x80"},
  {0x7703, "45x60"},         {0x7704, "90x120"},
  {0x7705, "120x170"},       {0x7706, "36x24x5"},
  {0x7707, "24x36x4"},       {0x7708, "60x170"},
  {0x7709, "60x120"},        {0x770A, "4x6 reflective"},
  {0x770B, "60x60x3"},       {0x770C, "24x36x6"},
  {0x770D, "24x65"},         {0x770E, "60x90"},
  {0x7715, "35 mm slide"},   {0x7277, "60 mm slide"},
  {0x7716, "slide feeder"},  {0x07D1, "60x180"},
  {0x07D2, "24x36x4"},       {0x07D3, "24x36x2"},
  {0x07D4, "24x65"},         {0x4810, "60x90"},
  {0x0409, "60x90"},         {0x4820, "60x80"},
  {0x0209, "60x80"},         {0x4840, "45x60"},
  {0x0109, "45x60"},         {0x4880, "4x5"},
  {0x0089, "4x5"},           {0x4900, "60x70"},
  {0x0049, "60x70"},         {0x6200, "60x60x2"},
  {0x0023, "60x60x2"},       {0x7C00, "24x36 / 36x24"},
  {0x001F, "24x36 / 36x24"}, {0x4001, "A4 reflective"},
  {0x0837, "A4 reflective"},
};

#define FLEXCOLOR_4_8_STD_HOLDER_COUNT     \
  (sizeof FLEXCOLOR_4_8_STD_HOLDER_TABLE / \
   sizeof FLEXCOLOR_4_8_STD_HOLDER_TABLE[0])

typedef struct holder_code_pair {
  uint16_t code;
  const char* id;
} holder_code_pair;

static const holder_code_pair HOLDER_CODE_PAIRS[] = {
  {0x770C, "24x217"},
  {0x770B, "3x6x6"},
};

#define HOLDER_CODE_PAIR_COUNT \
  (sizeof HOLDER_CODE_PAIRS / sizeof HOLDER_CODE_PAIRS[0])

const char* ft_get_holder_code_pair_at(uint32_t index, uint16_t* code) {
  if(index >= HOLDER_CODE_PAIR_COUNT) return NULL;
  *code = HOLDER_CODE_PAIRS[index].code;
  return HOLDER_CODE_PAIRS[index].id;
}

const char* ft_find_holder_id_by_code(uint16_t code) {
  if(code == 0) return NULL;
  for(uint32_t index = 0; index < HOLDER_CODE_PAIR_COUNT; index++) {
    if(HOLDER_CODE_PAIRS[index].code == code)
      return HOLDER_CODE_PAIRS[index].id;
  }
  return NULL;
}

const char* ft_find_flexcolor_holder_name(uint16_t code) {
  for(uint32_t index = 0; index < FLEXCOLOR_4_8_STD_HOLDER_COUNT; index++) {
    if(FLEXCOLOR_4_8_STD_HOLDER_TABLE[index].code == code) {
      return FLEXCOLOR_4_8_STD_HOLDER_TABLE[index].name;
    }
  }
  return NULL;
}

#define HOLDER_CODE_LEAD_PPI 525.0

int64_t ft_get_holder_code_lead_lines(double ppi) {
  return (int64_t)floor(
    FT_HOLDER_CODE_PREVIEW_EXTRA_LINES * ppi / HOLDER_CODE_LEAD_PPI + 1e-9);
}

int32_t ft_extend_preview_for_holder_code(uint8_t* scan_descriptor,
                                          uint8_t* end_descriptor) {
  uint32_t scan_drum_steps =
    ft_read_big_endian32(scan_descriptor, FT_SET_WINDOW_DRUM_BE32_OFFSET);
  uint32_t end_drum_steps =
    ft_read_big_endian32(end_descriptor, FT_SET_WINDOW_DRUM_BE32_OFFSET);
  if(scan_drum_steps < FT_HOLDER_CODE_PREVIEW_EARLIER_STEPS ||
     end_drum_steps < FT_HOLDER_CODE_PREVIEW_EARLIER_STEPS) {
    return -1;
  }
  uint32_t lines =
    ft_read_big_endian32(scan_descriptor, FT_SET_WINDOW_LINES_BE32_OFFSET);
  double ppi = ft_read_big_endian32(scan_descriptor,
                                    FT_SET_WINDOW_RESOLUTION_BE32_OFFSET) /
               (double)FT_RESOLUTION_FIELD_PER_PPI;
  uint32_t lead_lines = (uint32_t)ft_get_holder_code_lead_lines(ppi);
  ft_write_big_endian32(scan_descriptor, FT_SET_WINDOW_DRUM_BE32_OFFSET,
                        scan_drum_steps - FT_HOLDER_CODE_PREVIEW_EARLIER_STEPS);
  ft_write_big_endian32(scan_descriptor, FT_SET_WINDOW_LINES_BE32_OFFSET,
                        lines + lead_lines);
  ft_write_big_endian32(end_descriptor, FT_SET_WINDOW_DRUM_BE32_OFFSET,
                        end_drum_steps - FT_HOLDER_CODE_PREVIEW_EARLIER_STEPS);
  return 0;
}

#define CODE_WORD_NONE "none"
#define CODE_WORD_UNCLEAR "unclear"
#define CODE_HEX_DIGITS 4
#define HEX_DIGIT_BITS 4

static uint32_t hex_digit_from_the_top(uint16_t code, uint32_t index) {
  uint32_t shift = (CODE_HEX_DIGITS - 1 - index) * HEX_DIGIT_BITS;
  return (code >> shift) & 0xF;
}

static uint16_t shift_in_hex_digit(uint16_t value, int32_t hex_digit) {
  return (uint16_t)((value << HEX_DIGIT_BITS) | hex_digit);
}

void ft_format_holder_code(ft_holder_code_outcome outcome, uint16_t code,
                           char text[FT_HOLDER_CODE_TEXT_BYTES]) {
  static const char HEX[] = "0123456789ABCDEF";
  ft_text_buffer buffer = {
    .text = text, .capacity = FT_HOLDER_CODE_TEXT_BYTES, .length = 0};
  text[0] = 0;
  switch(outcome) {
    case FT_HOLDER_CODE_NOT_TRIED:
      break;
    case FT_HOLDER_CODE_FOUND:
      for(uint32_t index = 0; index < CODE_HEX_DIGITS; index++) {
        text[index] = HEX[hex_digit_from_the_top(code, index)];
      }
      text[CODE_HEX_DIGITS] = 0;
      break;
    case FT_HOLDER_CODE_TOO_FEW_LINES:
      ft_append_format(&buffer, "%s", CODE_WORD_NONE);
      break;
    case FT_HOLDER_CODE_CONFLICT:
      ft_append_format(&buffer, "%s", CODE_WORD_UNCLEAR);
      break;
  }
}

static int32_t read_hex_digit(char character) {
  if(character >= '0' && character <= '9') return character - '0';
  if(character >= 'A' && character <= 'F') return character - 'A' + 10;
  return -1;
}

bool ft_parse_holder_code(const char* text, ft_holder_code_outcome* outcome,
                          uint16_t* code) {
  if(strcmp(text, CODE_WORD_NONE) == 0) {
    *outcome = FT_HOLDER_CODE_TOO_FEW_LINES;
    *code = 0;
    return true;
  }
  if(strcmp(text, CODE_WORD_UNCLEAR) == 0) {
    *outcome = FT_HOLDER_CODE_CONFLICT;
    *code = 0;
    return true;
  }
  if(strlen(text) != CODE_HEX_DIGITS) return false;
  uint16_t value = 0;
  for(uint32_t index = 0; index < CODE_HEX_DIGITS; index++) {
    int32_t hex_digit = read_hex_digit(text[index]);
    if(hex_digit < 0) return false;
    value = shift_in_hex_digit(value, hex_digit);
  }
  *outcome = FT_HOLDER_CODE_FOUND;
  *code = value;
  return true;
}

static void copy_cut_to_fit(char* target, size_t capacity, const char* text) {
  ft_text_buffer buffer = {.text = target, .capacity = capacity, .length = 0};
  target[0] = 0;
  ft_append_format(&buffer, "%s", text);
}

static void decide_found(const char* choice, bool is_auto, uint16_t code,
                         ft_holder_decision* decision) {
  ft_text_buffer note = {
    .text = decision->note, .capacity = sizeof decision->note, .length = 0};
  const char* paired_id = ft_find_holder_id_by_code(code);
  bool is_paired_definition_valid = ft_find_holder(paired_id) != NULL;
  const char* flexcolor_name = ft_find_flexcolor_holder_name(code);
  if(paired_id != NULL && is_auto && is_paired_definition_valid) {
    copy_cut_to_fit(decision->type_or_empty_until_picked,
                    sizeof decision->type_or_empty_until_picked, paired_id);
  } else if(paired_id != NULL && is_auto) {
    ft_append_format(&note,
                     "barcode %s is holder %s, but its definition is invalid",
                     decision->code, paired_id);
  } else if(paired_id != NULL && strcmp(paired_id, choice) != 0) {
    ft_append_format(&note, "the barcode reads %s, not the %s picked",
                     paired_id, choice);
  } else if(paired_id == NULL && flexcolor_name != NULL && is_auto) {
    ft_append_format(&note, "barcode %s: FlexColor %s, not supported yet",
                     decision->code, flexcolor_name);
  } else if(paired_id == NULL && is_auto) {
    ft_append_format(&note, "barcode %s unknown", decision->code);
  } else if(paired_id == NULL && flexcolor_name != NULL) {
    ft_append_format(&note, "barcode %s: FlexColor %s, not the %s picked",
                     decision->code, flexcolor_name, choice);
  } else if(paired_id == NULL) {
    ft_append_format(&note, "barcode %s unknown, not the %s picked",
                     decision->code, choice);
  }
}

void ft_decide_holder(const char* choice, ft_holder_code_outcome outcome,
                      uint16_t code, ft_holder_decision* decision) {
  bool is_auto = strcmp(choice, FT_HOLDER_AUTO) == 0;
  copy_cut_to_fit(decision->type_or_empty_until_picked,
                  sizeof decision->type_or_empty_until_picked,
                  is_auto ? "" : choice);
  decision->note[0] = 0;
  ft_format_holder_code(outcome, code, decision->code);
  switch(outcome) {
    case FT_HOLDER_CODE_NOT_TRIED:
      break;
    case FT_HOLDER_CODE_FOUND:
      decide_found(choice, is_auto, code, decision);
      break;
    case FT_HOLDER_CODE_TOO_FEW_LINES:
      if(is_auto) {
        copy_cut_to_fit(
          decision->note, sizeof decision->note,
          "no barcode read off the holder: pick the holder and scan "
          "again");
      }
      break;
    case FT_HOLDER_CODE_CONFLICT:
      if(is_auto) {
        copy_cut_to_fit(decision->note, sizeof decision->note,
                        "the barcode read differently on its lines: pick the "
                        "holder and scan again");
      }
      break;
  }
}
