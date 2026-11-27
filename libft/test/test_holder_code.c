/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_holder_code: one line's code (synthetic lines shaped like the
 * scanner's, 2026-11-18: 666 px at 525 ppi, the code centred at px 313,
 * cells 0.79 mm), the vote over lines, FlexColor's names, our holders by
 * code, the preview descriptor's shift. */
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_holder.h"
#include "ft_holder_code.h"
#include "ft_preview.h"
#include "test/ftest.h"

#define PIXELS 666
#define PPI 525.0
#define DARK 300
#define WHITE 5000
/* where the code's middle lands across, measured */
#define CENTRE_PIXEL 313.0
/* a cell as the scanner measured it */
#define CELL_MM 0.786

static uint16_t g_green[PIXELS], g_dark[PIXELS], g_white[PIXELS];
static uint32_t g_noise_state = 1;

/* a small repeatable noise: -amplitude..amplitude */
static int32_t noise(int32_t amplitude) {
  g_noise_state = g_noise_state * 1103515245u + 12345u;
  return (int32_t)((g_noise_state >> 16) % (uint32_t)(2 * amplitude + 1)) -
         amplitude;
}

static void calibrate(void) {
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
    g_dark[pixel] = DARK;
    g_white[pixel] = WHITE;
  }
}

/* level (0..1 of white over dark) everywhere */
static void fill(double level) {
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
    g_green[pixel] = (uint16_t)(DARK + level * (WHITE - DARK));
  }
}

/* whether cell k of code is open */
static int is_open_cell(uint16_t code, uint32_t cell) {
  if(cell == 0 || cell == FT_HOLDER_CODE_CELLS - 1) return 1;
  if(cell % 2 == 1) return 0;
  /* cell 2 is bit 14, cell 30 bit 0 */
  return (code >> (FT_HOLDER_CODE_BITS - cell / 2)) & 1;
}

/* the code drawn on the closed holder, centred at centre, cells of
 * cell_mm, noise_counts of noise on every pixel */
static void draw(uint16_t code, double centre, double cell_mm,
                 int32_t noise_counts) {
  double cell_pixels = cell_mm * PPI / 25.4;
  double origin = centre - cell_pixels * FT_HOLDER_CODE_CELLS / 2;
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
    double level = 0.05;
    double at = (pixel + 0.5 - origin) / cell_pixels;
    if(at >= 0 &&
       at < FT_HOLDER_CODE_CELLS &&
       is_open_cell(code, (uint32_t)at)) {
      level = 0.95;
    }
    int32_t value =
      DARK + (int32_t)(level * (WHITE - DARK)) + noise(noise_counts);
    g_green[pixel] = (uint16_t)value;
  }
}

static int read_line(uint16_t* code) {
  return ft_read_holder_code_line(g_green, g_dark, g_white, PIXELS, PPI, code);
}

static void test_codes(void) {
  static const uint16_t CODES[] = {0x770C, 0x0001, 0x4000,
                                   0x7FFF, 0x001F, 0x07D1};
  calibrate();
  for(uint32_t index = 0; index < sizeof CODES / sizeof CODES[0]; index++) {
    uint16_t code = 0xFFFF;
    draw(CODES[index], CENTRE_PIXEL, CELL_MM, 0);
    CHECK(read_line(&code));
    CHECK(code == CODES[index]);
  }
}

static void test_scale_place_noise(void) {
  uint16_t code = 0;
  calibrate();
  /* nominal cells, elsewhere across, with noise */
  draw(0x770C, 330.0, FT_HOLDER_CODE_CELL_MM, 150);
  CHECK(read_line(&code) && code == 0x770C);
  /* 3 % small: still inside the tolerance */
  draw(0x770C, CENTRE_PIXEL, FT_HOLDER_CODE_CELL_MM * 0.97, 150);
  CHECK(read_line(&code) && code == 0x770C);
  /* 6 % small: as far off as a wrong pair of slots, not the code */
  code = 1;
  draw(0x770C, CENTRE_PIXEL, FT_HOLDER_CODE_CELL_MM * 0.94, 0);
  CHECK(read_line(&code) == 0 && code == 1);
}

static void test_not_a_code(void) {
  uint16_t code = 7;
  calibrate();
  /* an open aperture, the closed holder, an even grey */
  fill(0.95);
  CHECK(read_line(&code) == 0);
  fill(0.05);
  CHECK(read_line(&code) == 0);
  fill(0.6);
  CHECK(read_line(&code) == 0);
  CHECK(code == 7);
  /* code 0: only the start and stop slots, as a frame gap can look */
  draw(0x0000, CENTRE_PIXEL, CELL_MM, 0);
  CHECK(read_line(&code) == 0);
  /* the code cut by the line's end */
  draw(0x770C, 640.0, CELL_MM, 0);
  CHECK(read_line(&code) == 0);
  /* no calibration: white not above dark */
  draw(0x770C, CENTRE_PIXEL, CELL_MM, 0);
  memset(g_white, 0, sizeof g_white);
  CHECK(read_line(&code) == 0);
  CHECK(ft_read_holder_code_line(NULL, g_dark, g_white, PIXELS, PPI, &code) ==
        0);
}

static void test_broken_pattern(void) {
  uint16_t code = 0;
  double cell_pixels = CELL_MM * PPI / 25.4;
  double origin = CENTRE_PIXEL - cell_pixels * FT_HOLDER_CODE_CELLS / 2;
  calibrate();
  /* closed cell 5 opened: not a code */
  draw(0x770C, CENTRE_PIXEL, CELL_MM, 0);
  for(uint32_t pixel = (uint32_t)(origin + 5 * cell_pixels);
      pixel < (uint32_t)(origin + 6 * cell_pixels); pixel++) {
    g_green[pixel] = WHITE;
  }
  CHECK(read_line(&code) == 0);
  /* a data cell half way grey: neither open nor closed */
  draw(0x770C, CENTRE_PIXEL, CELL_MM, 0);
  for(uint32_t pixel = (uint32_t)(origin + 4 * cell_pixels);
      pixel < (uint32_t)(origin + 5 * cell_pixels); pixel++) {
    g_green[pixel] = (uint16_t)(DARK + 0.55 * (WHITE - DARK));
  }
  CHECK(read_line(&code) == 0);
  /* a stray slot left of the start: the start is still found */
  draw(0x770C, CENTRE_PIXEL, CELL_MM, 0);
  for(uint32_t pixel = 20; pixel < 30; pixel++) g_green[pixel] = WHITE;
  CHECK(read_line(&code) && code == 0x770C);
}

static void test_votes(void) {
  ft_holder_code_votes votes;
  uint16_t code = 0;
  memset(&votes, 0, sizeof votes);
  CHECK(ft_get_holder_code_outcome(&votes, &code) == FT_HOLDER_CODE_NO_CODE);
  for(uint32_t line = 0; line < FT_HOLDER_CODE_MIN_LINES - 1; line++) {
    ft_count_holder_code_line(&votes, true, 0x770C);
    ft_count_holder_code_line(&votes, false, 0x1234);
  }
  CHECK(ft_get_holder_code_outcome(&votes, &code) == FT_HOLDER_CODE_NO_CODE);
  CHECK(code == 0);
  ft_count_holder_code_line(&votes, true, 0x770C);
  CHECK(ft_get_holder_code_outcome(&votes, &code) == FT_HOLDER_CODE_FOUND);
  CHECK(code == 0x770C);
  ft_count_holder_code_line(&votes, true, 0x7709);
  CHECK(ft_get_holder_code_outcome(&votes, &code) == FT_HOLDER_CODE_CONFLICT);
  /* zero is "never tried" */
  CHECK(FT_HOLDER_CODE_NOT_READ == 0);
}

static void test_names(void) {
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x770C), "24x36x6") == 0);
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x7709), "60x120") == 0);
  /* an older code and the same code read backwards */
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x7C00), "24x36 / 36x24") == 0);
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x001F), "24x36 / 36x24") == 0);
  CHECK(ft_find_flexcolor_holder_name(0x1234) == NULL);
}

/* our holders by their code */
static void test_our_holders(void) {
  const ft_holder* holder = ft_find_holder_by_code(0x770C);
  CHECK(holder != NULL && strcmp(holder->name, "24x217") == 0);
  CHECK(ft_find_holder_by_code(0x7709) == NULL);
  CHECK(ft_find_holder_by_code(0) == NULL);
}

static void test_descriptor(void) {
  uint8_t scan[FT_DESCRIPTOR_BYTES], end[FT_DESCRIPTOR_BYTES];
  memset(scan, 0, sizeof scan);
  memset(end, 0, sizeof end);
  /* FlexColor's standard preview: drum 24500, 4795 lines; its end
   * descriptor the same drum, no lines */
  ft_write_big_endian32(scan, FT_DESCRIPTOR_DRUM_OFFSET, 24500);
  ft_write_big_endian32(scan, FT_DESCRIPTOR_LINES_OFFSET, 4795);
  ft_write_big_endian32(end, FT_DESCRIPTOR_DRUM_OFFSET, 24500);
  CHECK(ft_extend_preview_for_holder_code(scan, end) == 0);
  CHECK(ft_read_big_endian32(scan, FT_DESCRIPTOR_DRUM_OFFSET) == 12500);
  CHECK(ft_read_big_endian32(scan, FT_DESCRIPTOR_LINES_OFFSET) == 5453);
  CHECK(ft_read_big_endian32(end, FT_DESCRIPTOR_DRUM_OFFSET) == 12500);
  CHECK(ft_read_big_endian32(end, FT_DESCRIPTOR_LINES_OFFSET) == 0);
  /* pinned: the measured shift */
  CHECK(FT_HOLDER_CODE_DRUM_STEPS == 12000);
  CHECK(FT_HOLDER_CODE_LEAD_LINES == 658);
  /* one drum position too low: neither touched */
  ft_write_big_endian32(end, FT_DESCRIPTOR_DRUM_OFFSET, 11999);
  CHECK(ft_extend_preview_for_holder_code(scan, end) == -1);
  CHECK(ft_read_big_endian32(scan, FT_DESCRIPTOR_DRUM_OFFSET) == 12500);
  CHECK(ft_read_big_endian32(scan, FT_DESCRIPTOR_LINES_OFFSET) == 5453);
  CHECK(ft_read_big_endian32(end, FT_DESCRIPTOR_DRUM_OFFSET) == 11999);
}

/* the code's text both ways */
static void test_code_text(void) {
  char text[FT_HOLDER_CODE_TEXT_MAX];
  ft_holder_code_outcome outcome = FT_HOLDER_CODE_NOT_READ;
  uint16_t code = 1;
  ft_format_holder_code(FT_HOLDER_CODE_FOUND, 0x770C, text);
  CHECK(strcmp(text, "770C") == 0);
  CHECK(ft_parse_holder_code(text, &outcome, &code));
  CHECK(outcome == FT_HOLDER_CODE_FOUND && code == 0x770C);
  /* leading zeros kept */
  ft_format_holder_code(FT_HOLDER_CODE_FOUND, 0x001F, text);
  CHECK(strcmp(text, "001F") == 0);
  ft_format_holder_code(FT_HOLDER_CODE_NO_CODE, 0, text);
  CHECK(strcmp(text, "none") == 0);
  CHECK(ft_parse_holder_code(text, &outcome, &code));
  CHECK(outcome == FT_HOLDER_CODE_NO_CODE && code == 0);
  ft_format_holder_code(FT_HOLDER_CODE_CONFLICT, 0, text);
  CHECK(strcmp(text, "unclear") == 0);
  CHECK(ft_parse_holder_code(text, &outcome, &code));
  CHECK(outcome == FT_HOLDER_CODE_CONFLICT);
  ft_format_holder_code(FT_HOLDER_CODE_NOT_READ, 0x770C, text);
  CHECK(strcmp(text, "") == 0);
  /* anything else: refused, untouched */
  const char* bad[] = {"", "770c", "770", "770C0", "77G0", "None"};
  for(uint32_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    outcome = FT_HOLDER_CODE_FOUND;
    code = 7;
    CHECK(ft_parse_holder_code(bad[index], &outcome, &code) == false);
    CHECK(outcome == FT_HOLDER_CODE_FOUND && code == 7);
  }
}

/* decide(choice, outcome, code) into g_decision */
static ft_holder_decision g_decision;
static void decide(const char* choice, ft_holder_code_outcome outcome,
                   uint16_t code) {
  memset(&g_decision, 'x', sizeof g_decision);
  ft_decide_holder(choice, outcome, code, &g_decision);
}

/* "auto": the holder the barcode names; a note when it names none we
 * have (moved from Sancho's strip_holder, 2026-11-27) */
static void test_decide_auto(void) {
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.type, "24x217") == 0);
  CHECK(strcmp(g_decision.code, "770C") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
  /* a holder FlexColor knows and we do not */
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_FOUND, 0x7709);
  CHECK(strcmp(g_decision.type, "") == 0);
  CHECK(strcmp(g_decision.code, "7709") == 0);
  CHECK(strcmp(g_decision.note,
               "barcode 7709: FlexColor 60x120, not supported yet") == 0);
  /* a code FlexColor does not know either */
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_FOUND, 0x1234);
  CHECK(strcmp(g_decision.type, "") == 0);
  CHECK(strcmp(g_decision.note, "barcode 1234 unknown") == 0);
  /* none read, or the lines disagreeing */
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_NO_CODE, 0);
  CHECK(strcmp(g_decision.type, "") == 0);
  CHECK(strcmp(g_decision.code, "none") == 0);
  CHECK(strcmp(g_decision.note,
               "no barcode read off the holder: pick the holder and scan "
               "again") == 0);
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_CONFLICT, 0);
  CHECK(strcmp(g_decision.code, "unclear") == 0);
  CHECK(strcmp(g_decision.note,
               "the barcode read differently on its lines: pick the holder "
               "and scan again") == 0);
  /* not read: no type, no code, nothing to say */
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_NOT_READ, 0x770C);
  CHECK(strcmp(g_decision.type, "") == 0);
  CHECK(strcmp(g_decision.code, "") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
}

/* a holder picked: it stands; a note when the barcode disagrees */
static void test_decide_picked(void) {
  decide("24x217", FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.type, "24x217") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
  decide("24x217", FT_HOLDER_CODE_FOUND, 0x7709);
  CHECK(strcmp(g_decision.type, "24x217") == 0);
  CHECK(strcmp(g_decision.note,
               "barcode 7709: FlexColor 60x120, not the 24x217 picked") == 0);
  decide("24x217", FT_HOLDER_CODE_FOUND, 0x1234);
  CHECK(strcmp(g_decision.note,
               "barcode 1234 unknown, not the 24x217 picked") == 0);
  /* one of ours, not the one picked */
  decide("36x24", FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.type, "36x24") == 0);
  CHECK(strcmp(g_decision.note,
               "the barcode reads 24x217, not the 36x24 picked") == 0);
  /* nothing read off a picked holder: nothing to say */
  decide("24x217", FT_HOLDER_CODE_NO_CODE, 0);
  CHECK(strcmp(g_decision.code, "none") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
  decide("24x217", FT_HOLDER_CODE_CONFLICT, 0);
  CHECK(strcmp(g_decision.note, "") == 0);
  decide("24x217", FT_HOLDER_CODE_NOT_READ, 0);
  CHECK(strcmp(g_decision.type, "24x217") == 0);
  CHECK(strcmp(g_decision.code, "") == 0);
  /* a pick too long for the type: cut, still NUL-terminated */
  char longer[FT_HOLDER_TYPE_MAX + 8];
  memset(longer, 'h', sizeof longer - 1);
  longer[sizeof longer - 1] = 0;
  decide(longer, FT_HOLDER_CODE_NOT_READ, 0);
  CHECK(strlen(g_decision.type) == FT_HOLDER_TYPE_MAX - 1);
}

int main(void) {
  test_code_text();
  test_decide_auto();
  test_decide_picked();
  test_codes();
  test_scale_place_noise();
  test_not_a_code();
  test_broken_pattern();
  test_votes();
  test_names();
  test_our_holders();
  test_descriptor();
  return TEST_DONE();
}
