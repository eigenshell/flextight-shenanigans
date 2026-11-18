/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_holder_code.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_endian.h"
#include "ft_preview.h"

/* mm in an inch: pixels = mm x ppi / MM_PER_INCH */
#define MM_PER_INCH 25.4
/* bright runs shorter than this are noise, not a slot (FlexColor's) */
#define MIN_SLOT_PIXELS 3
/* the start and stop slots' distance may be off nominal by this part
 * (the holder's print, the optics' scale: measured -1.75 %). A wrong
 * pair of open cells is an even number of cells off, 30 or 34 of 32
 * (6.25 %), so this stays well under that. */
#define SPAN_TOLERANCE 0.04
/* a cell holds open or closed when a run of cell/RUN_DIVIDER pixels in
 * it does (FlexColor's) */
#define RUN_DIVIDER 7
/* open slots looked at in one line; a line with more is not the code */
#define MAX_SLOTS 64

/* What one pixel shows. */
typedef enum pixel_kind {
  /* light through a slot */
  PIXEL_OPEN,
  /* the holder */
  PIXEL_CLOSED,
  /* in between, or a pixel without calibration */
  PIXEL_UNSURE
} pixel_kind;

/* One line and its calibration, as the decoder reads it. */
typedef struct code_line {
  /* the line's green counts and each pixel's dark and white level */
  const uint16_t* green;
  const uint16_t* dark;
  const uint16_t* white;
  /* pixels in the line */
  uint32_t pixel_count;
} code_line;

/* One run of open pixels: first and last pixel. */
typedef struct slot {
  uint32_t first, last;
} slot;

static pixel_kind classify_pixel(const code_line* line, uint32_t pixel) {
  int32_t dark = line->dark[pixel];
  int32_t full = (int32_t)line->white[pixel] - dark;
  int32_t level = (int32_t)line->green[pixel] - dark;
  if(full <= 0) return PIXEL_UNSURE;
  /* open above 3/4 of full, closed below 3/8 (integers: x4 and x8) */
  if(4 * level > 3 * full) return PIXEL_OPEN;
  if(8 * level < 3 * full) return PIXEL_CLOSED;
  return PIXEL_UNSURE;
}

/* The line's open runs of at least MIN_SLOT_PIXELS. Returns how many
 * went into slots, or -1 when there are more than MAX_SLOTS. */
static int32_t find_slots(const code_line* line, slot slots[MAX_SLOTS]) {
  int32_t count = 0;
  uint32_t pixel = 0;
  while(pixel < line->pixel_count) {
    if(classify_pixel(line, pixel) != PIXEL_OPEN) {
      pixel++;
      continue;
    }
    uint32_t first = pixel;
    while(pixel < line->pixel_count &&
          classify_pixel(line, pixel) == PIXEL_OPEN) {
      pixel++;
    }
    if(pixel - first < MIN_SLOT_PIXELS) continue;
    if(count == MAX_SLOTS) return -1;
    slots[count].first = first;
    slots[count].last = pixel - 1;
    count++;
  }
  return count;
}

/* Whether pixels first..last (inside the line) hold a run of at least
 * run_pixels pixels of kind. */
static bool has_run(const code_line* line, uint32_t first, uint32_t last,
                    pixel_kind kind, uint32_t run_pixels) {
  uint32_t run = 0;
  for(uint32_t pixel = first; pixel <= last; pixel++) {
    if(classify_pixel(line, pixel) == kind) {
      run++;
      if(run >= run_pixels) return true;
    } else {
      run = 0;
    }
  }
  return false;
}

/* Reads the 33 cells between the start slot's centre start_centre and
 * the stop slot's centre stop_centre (pixels). Returns true with *code
 * when every cell is clearly open or closed and the fixed cells are
 * right. */
static bool read_cells(const code_line* line, double start_centre,
                       double stop_centre, uint16_t* code) {
  /* the two centres are 32 cells apart; cell k starts half a cell
   * before its centre */
  double cell_pixels =
    (stop_centre - start_centre) / (FT_HOLDER_CODE_CELLS - 1);
  double origin = start_centre - cell_pixels / 2;
  double end = origin + cell_pixels * FT_HOLDER_CODE_CELLS;
  if(origin < 0 || end > (double)line->pixel_count) return false;
  uint32_t run_pixels = (uint32_t)(cell_pixels / RUN_DIVIDER);
  if(run_pixels < 1) run_pixels = 1;
  uint16_t value = 0;
  for(uint32_t cell = 0; cell < FT_HOLDER_CODE_CELLS; cell++) {
    /* safe: origin >= 0, so every cell start is too */
    uint32_t first = (uint32_t)(origin + cell_pixels * cell);
    uint32_t last = (uint32_t)(origin + cell_pixels * (cell + 1));
    /* leave the cell's first and last pixel out: they may straddle the
     * slot's edge (FlexColor's 1..u-1) */
    first++;
    if(last >= line->pixel_count) last = line->pixel_count - 1;
    if(last > first) last--;
    bool is_open = has_run(line, first, last, PIXEL_OPEN, run_pixels);
    bool is_closed = has_run(line, first, last, PIXEL_CLOSED, run_pixels);
    if(is_open == is_closed) return false;
    bool is_fixed_open = cell == 0 || cell == FT_HOLDER_CODE_CELLS - 1;
    bool is_fixed_closed = cell % 2 == 1;
    if(is_fixed_open && is_open == false) return false;
    if(is_fixed_closed && is_open) return false;
    if(is_fixed_open || is_fixed_closed) continue;
    /* data cell 2..30: cell 2 is bit 14, cell 30 is bit 0. Shift the
     * value left one bit and put this cell in the lowest bit. */
    value = (uint16_t)((value << 1) | (is_open ? 1 : 0));
  }
  /* no data slot at all is just two bright things the right distance
   * apart (a frame gap reads so); no holder carries code 0 */
  if(value == 0) return false;
  *code = value;
  return true;
}

bool ft_read_holder_code_line(const uint16_t* green, const uint16_t* dark,
                              const uint16_t* white, uint32_t pixel_count,
                              double ppi, uint16_t* code) {
  if(green == NULL || dark == NULL || white == NULL || ppi <= 0) return false;
  code_line line;
  line.green = green;
  line.dark = dark;
  line.white = white;
  line.pixel_count = pixel_count;
  slot slots[MAX_SLOTS];
  int32_t slot_count = find_slots(&line, slots);
  double span_pixels =
    FT_HOLDER_CODE_CELL_MM * ppi / MM_PER_INCH * (FT_HOLDER_CODE_CELLS - 1);
  /* any open slot may be the start: try each with each later slot the
   * right distance away as the stop, until the cells read */
  for(int32_t start = 0; start < slot_count; start++) {
    double start_centre = (slots[start].first + slots[start].last) / 2.0;
    for(int32_t stop = start + 1; stop < slot_count; stop++) {
      double stop_centre = (slots[stop].first + slots[stop].last) / 2.0;
      double distance = stop_centre - start_centre;
      if(distance > span_pixels * (1 + SPAN_TOLERANCE)) break;
      if(distance < span_pixels * (1 - SPAN_TOLERANCE)) continue;
      if(read_cells(&line, start_centre, stop_centre, code)) return true;
    }
  }
  return false;
}

void ft_count_holder_code_line(ft_holder_code_votes* votes, bool found,
                               uint16_t code) {
  if(found == false) return;
  if(votes->matching_lines == 0 && votes->other_lines == 0) {
    votes->code = code;
  }
  if(code == votes->code) {
    votes->matching_lines++;
  } else {
    votes->other_lines++;
  }
}

ft_holder_code_outcome ft_get_holder_code_outcome(
  const ft_holder_code_votes* votes, uint16_t* code) {
  if(votes->other_lines > 0) return FT_HOLDER_CODE_CONFLICT;
  if(votes->matching_lines < FT_HOLDER_CODE_MIN_LINES) {
    return FT_HOLDER_CODE_NO_CODE;
  }
  *code = votes->code;
  return FT_HOLDER_CODE_FOUND;
}

/* One entry of FlexColor's holder table (_kStdHolderTable). */
typedef struct flexcolor_holder {
  /* the code on the holder */
  uint16_t code;
  /* FlexColor's name for it */
  const char* name;
} flexcolor_holder;

/* FlexColor 4.8's holder codes (static RE, 2026-11-18). The older
 * holders' codes come in pairs, each the other read backwards. */
static const flexcolor_holder FLEXCOLOR_HOLDERS[] = {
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

/* entries in FLEXCOLOR_HOLDERS: the array's bytes over one entry's */
#define FLEXCOLOR_HOLDER_COUNT \
  (sizeof FLEXCOLOR_HOLDERS / sizeof FLEXCOLOR_HOLDERS[0])

const char* ft_find_flexcolor_holder_name(uint16_t code) {
  for(uint32_t index = 0; index < FLEXCOLOR_HOLDER_COUNT; index++) {
    if(FLEXCOLOR_HOLDERS[index].code == code) {
      return FLEXCOLOR_HOLDERS[index].name;
    }
  }
  return NULL;
}

int32_t ft_extend_preview_for_holder_code(uint8_t* scan, uint8_t* end) {
  uint32_t scan_drum_steps =
    ft_read_big_endian32(scan, FT_DESCRIPTOR_DRUM_OFFSET);
  uint32_t end_drum_steps =
    ft_read_big_endian32(end, FT_DESCRIPTOR_DRUM_OFFSET);
  if(scan_drum_steps < FT_HOLDER_CODE_DRUM_STEPS ||
     end_drum_steps < FT_HOLDER_CODE_DRUM_STEPS) {
    return -1;
  }
  uint32_t lines = ft_read_big_endian32(scan, FT_DESCRIPTOR_LINES_OFFSET);
  ft_write_big_endian32(scan, FT_DESCRIPTOR_DRUM_OFFSET,
                        scan_drum_steps - FT_HOLDER_CODE_DRUM_STEPS);
  ft_write_big_endian32(scan, FT_DESCRIPTOR_LINES_OFFSET,
                        lines + FT_HOLDER_CODE_LEAD_LINES);
  ft_write_big_endian32(end, FT_DESCRIPTOR_DRUM_OFFSET,
                        end_drum_steps - FT_HOLDER_CODE_DRUM_STEPS);
  return 0;
}
