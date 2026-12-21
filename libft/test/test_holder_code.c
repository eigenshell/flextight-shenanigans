/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_holder.h"
#include "ft_holder_code.h"
#include "ft_preview.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define PIXELS 666
#define PPI 525.0
#define DARK 300
#define WHITE 5000
#define MEASURED_CENTRE_PIXEL 313.0
#define MEASURED_CELL_MM 0.786
#define STANDARD_PREVIEW_DRUM_STEPS 24500
#define STANDARD_PREVIEW_LINES 4795
#define STANDARD_PREVIEW_RESOLUTION_FIELD 5250000
#define MEDIUM_PREVIEW_RESOLUTION_FIELD 2666667
#define MEDIUM_PREVIEW_LINES 1979

static uint16_t g_green[PIXELS], g_dark[PIXELS], g_white[PIXELS];
static uint32_t g_noise_state = 1;

static int32_t repeatable_noise_within(int32_t amplitude) {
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

static void fill(double fraction_of_white) {
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
    g_green[pixel] = (uint16_t)(DARK + fraction_of_white * (WHITE - DARK));
  }
}

static int is_open_cell(uint16_t code, uint32_t cell) {
  if(cell == 0 || cell == FT_HOLDER_CODE_CELLS - 1) return 1;
  if(cell % 2 == 1) return 0;
  return (code >> (FT_HOLDER_CODE_BITS - cell / 2)) & 1;
}

static void draw(uint16_t code, double centre_pixel, double cell_mm,
                 int32_t noise_counts) {
  double cell_pixels = cell_mm * PPI / 25.4;
  double origin = centre_pixel - cell_pixels * FT_HOLDER_CODE_CELLS / 2;
  for(uint32_t pixel = 0; pixel < PIXELS; pixel++) {
    double level = 0.05;
    double at = (pixel + 0.5 - origin) / cell_pixels;
    if(at >= 0 &&
       at < FT_HOLDER_CODE_CELLS &&
       is_open_cell(code, (uint32_t)at)) {
      level = 0.95;
    }
    int32_t value = DARK +
                    (int32_t)(level * (WHITE - DARK)) +
                    repeatable_noise_within(noise_counts);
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
    draw(CODES[index], MEASURED_CENTRE_PIXEL, MEASURED_CELL_MM, 0);
    CHECK(read_line(&code));
    CHECK(code == CODES[index]);
  }
}

static void test_reads_nominal_cells_elsewhere_across_with_noise(void) {
  uint16_t code = 0;
  calibrate();
  draw(0x770C, 330.0, FT_HOLDER_CODE_CELL_MM, 150);
  CHECK(read_line(&code) && code == 0x770C);
}

static void test_reads_cells_3_percent_small(void) {
  uint16_t code = 0;
  calibrate();
  draw(0x770C, MEASURED_CENTRE_PIXEL, FT_HOLDER_CODE_CELL_MM * 0.97, 150);
  CHECK(read_line(&code) && code == 0x770C);
}

static void test_cells_6_percent_small_are_a_wrong_slot_pair_not_the_code(
  void) {
  uint16_t code = 1;
  calibrate();
  draw(0x770C, MEASURED_CENTRE_PIXEL, FT_HOLDER_CODE_CELL_MM * 0.94, 0);
  CHECK(read_line(&code) == 0 && code == 1);
}

static void test_open_closed_or_grey_lines_hold_no_code(void) {
  uint16_t code = 7;
  calibrate();
  fill(0.95);
  CHECK(read_line(&code) == 0);
  fill(0.05);
  CHECK(read_line(&code) == 0);
  fill(0.6);
  CHECK(read_line(&code) == 0);
  CHECK(code == 7);
}

static void test_code_0_is_never_read_as_a_frame_gap_looks_like_it(void) {
  uint16_t code = 7;
  calibrate();
  draw(0x0000, MEASURED_CENTRE_PIXEL, MEASURED_CELL_MM, 0);
  CHECK(read_line(&code) == 0);
}

static void test_code_cut_by_the_line_end_is_not_read(void) {
  uint16_t code = 7;
  calibrate();
  draw(0x770C, 640.0, MEASURED_CELL_MM, 0);
  CHECK(read_line(&code) == 0);
}

static void test_line_whose_white_is_not_above_dark_is_not_read(void) {
  uint16_t code = 7;
  calibrate();
  draw(0x770C, MEASURED_CENTRE_PIXEL, MEASURED_CELL_MM, 0);
  memset(g_white, 0, sizeof g_white);
  CHECK(read_line(&code) == 0);
  CHECK(ft_read_holder_code_line(NULL, g_dark, g_white, PIXELS, PPI, &code) ==
        0);
}

static double cell_start_pixel(uint32_t cell) {
  double cell_pixels = MEASURED_CELL_MM * PPI / 25.4;
  double origin =
    MEASURED_CENTRE_PIXEL - cell_pixels * FT_HOLDER_CODE_CELLS / 2;
  return origin + cell * cell_pixels;
}

static void test_opened_closed_cell_breaks_the_code(void) {
  uint16_t code = 0;
  calibrate();
  draw(0x770C, MEASURED_CENTRE_PIXEL, MEASURED_CELL_MM, 0);
  for(uint32_t pixel = (uint32_t)cell_start_pixel(5);
      pixel < (uint32_t)cell_start_pixel(6); pixel++) {
    g_green[pixel] = WHITE;
  }
  CHECK(read_line(&code) == 0);
}

static void test_grey_data_cell_breaks_the_code(void) {
  uint16_t code = 0;
  calibrate();
  draw(0x770C, MEASURED_CENTRE_PIXEL, MEASURED_CELL_MM, 0);
  for(uint32_t pixel = (uint32_t)cell_start_pixel(4);
      pixel < (uint32_t)cell_start_pixel(5); pixel++) {
    g_green[pixel] = (uint16_t)(DARK + 0.55 * (WHITE - DARK));
  }
  CHECK(read_line(&code) == 0);
}

static void test_stray_slot_left_of_the_start_is_skipped(void) {
  uint16_t code = 0;
  calibrate();
  draw(0x770C, MEASURED_CENTRE_PIXEL, MEASURED_CELL_MM, 0);
  for(uint32_t pixel = 20; pixel < 30; pixel++) g_green[pixel] = WHITE;
  CHECK(read_line(&code) && code == 0x770C);
}

static void test_votes(void) {
  ft_holder_code_votes votes;
  uint16_t code = 0;
  memset(&votes, 0, sizeof votes);
  CHECK(ft_get_holder_code_outcome(&votes, &code) ==
        FT_HOLDER_CODE_TOO_FEW_LINES);
  for(uint32_t line = 0; line < FT_HOLDER_CODE_MIN_AGREEING_LINES - 1; line++) {
    ft_count_holder_code_line(&votes, true, 0x770C);
    ft_count_holder_code_line(&votes, false, 0x1234);
  }
  CHECK(ft_get_holder_code_outcome(&votes, &code) ==
        FT_HOLDER_CODE_TOO_FEW_LINES);
  CHECK(code == 0);
  ft_count_holder_code_line(&votes, true, 0x770C);
  CHECK(ft_get_holder_code_outcome(&votes, &code) == FT_HOLDER_CODE_FOUND);
  CHECK(code == 0x770C);
  ft_count_holder_code_line(&votes, true, 0x7709);
  CHECK(ft_get_holder_code_outcome(&votes, &code) == FT_HOLDER_CODE_CONFLICT);
}

static void test_zeroed_outcome_means_never_tried(void) {
  CHECK(FT_HOLDER_CODE_NOT_TRIED == 0);
}

static void test_names(void) {
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x770C), "24x36x6") == 0);
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x7709), "60x120") == 0);
  CHECK(ft_find_flexcolor_holder_name(0x1234) == NULL);
}

static void test_older_codes_read_backwards_give_the_same_name(void) {
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x7C00), "24x36 / 36x24") == 0);
  CHECK(strcmp(ft_find_flexcolor_holder_name(0x001F), "24x36 / 36x24") == 0);
}

static void test_our_holders_by_code(void) {
  CHECK(strcmp(ft_find_holder_id_by_code(0x770C), "24x217") == 0);
  CHECK(strcmp(ft_find_holder_id_by_code(0x770B), "3x6x6") == 0);
  CHECK(ft_find_holder_id_by_code(0x7709) == NULL);
  CHECK(ft_find_holder_id_by_code(0) == NULL);
}

static void make_standard_preview(uint8_t scan[FT_SET_WINDOW_DESCRIPTOR_BYTES],
                                  uint8_t end[FT_SET_WINDOW_DESCRIPTOR_BYTES]) {
  memset(scan, 0, FT_SET_WINDOW_DESCRIPTOR_BYTES);
  memset(end, 0, FT_SET_WINDOW_DESCRIPTOR_BYTES);
  ft_write_big_endian32(scan, FT_SET_WINDOW_DRUM_BE32_OFFSET,
                        STANDARD_PREVIEW_DRUM_STEPS);
  ft_write_big_endian32(scan, FT_SET_WINDOW_LINES_BE32_OFFSET,
                        STANDARD_PREVIEW_LINES);
  ft_write_big_endian32(end, FT_SET_WINDOW_DRUM_BE32_OFFSET,
                        STANDARD_PREVIEW_DRUM_STEPS);
  ft_write_big_endian32(scan, FT_SET_WINDOW_RESOLUTION_BE32_OFFSET,
                        STANDARD_PREVIEW_RESOLUTION_FIELD);
}

static void test_standard_preview_starts_12000_steps_and_658_lines_early(void) {
  uint8_t scan[FT_SET_WINDOW_DESCRIPTOR_BYTES],
    end[FT_SET_WINDOW_DESCRIPTOR_BYTES];
  make_standard_preview(scan, end);
  CHECK(ft_extend_preview_for_holder_code(scan, end) == 0);
  CHECK(ft_read_big_endian32(scan, FT_SET_WINDOW_DRUM_BE32_OFFSET) == 12500);
  CHECK(ft_read_big_endian32(scan, FT_SET_WINDOW_LINES_BE32_OFFSET) == 5453);
  CHECK(ft_read_big_endian32(end, FT_SET_WINDOW_DRUM_BE32_OFFSET) == 12500);
  CHECK(ft_read_big_endian32(end, FT_SET_WINDOW_LINES_BE32_OFFSET) == 0);
  CHECK(FT_HOLDER_CODE_PREVIEW_EARLIER_STEPS == 12000);
  CHECK(FT_HOLDER_CODE_PREVIEW_EXTRA_LINES == 658);
}

static void test_lead_lines_follow_the_ppi(void) {
  CHECK(ft_get_holder_code_lead_lines(525.0) == 658);
  CHECK(ft_get_holder_code_lead_lines(266.6667) == 334);
}

static void test_lead_and_body_never_pass_the_holder_end_from_the_real_start(
  void) {
  const char* ids[] = {"24x217", "3x6x6"};
  for(size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
    const ft_holder* holder = ft_find_holder(ids[i]);
    for(uint32_t resolution = 2000000; resolution <= 63000000;
        resolution += 1111) {
      double ppi = resolution / 10000.0;
      double exact = FT_HOLDER_CODE_PREVIEW_EXTRA_LINES * ppi / 525.0 +
                     holder->end_mm / 25.4 * ppi;
      CHECK(ft_get_holder_code_lead_lines(ppi) +
              ft_get_holder_end_lines(holder, resolution) <=
            (int64_t)floor(exact + 1e-9));
    }
  }
}

static void test_a_266_ppi_preview_starts_12000_steps_and_334_lines_early(
  void) {
  uint8_t scan[FT_SET_WINDOW_DESCRIPTOR_BYTES],
    end[FT_SET_WINDOW_DESCRIPTOR_BYTES];
  make_standard_preview(scan, end);
  ft_write_big_endian32(scan, FT_SET_WINDOW_RESOLUTION_BE32_OFFSET,
                        MEDIUM_PREVIEW_RESOLUTION_FIELD);
  ft_write_big_endian32(scan, FT_SET_WINDOW_LINES_BE32_OFFSET,
                        MEDIUM_PREVIEW_LINES);
  CHECK(ft_extend_preview_for_holder_code(scan, end) == 0);
  CHECK(ft_read_big_endian32(scan, FT_SET_WINDOW_DRUM_BE32_OFFSET) == 12500);
  CHECK(ft_read_big_endian32(scan, FT_SET_WINDOW_LINES_BE32_OFFSET) ==
        MEDIUM_PREVIEW_LINES + 334);
  CHECK(ft_read_big_endian32(end, FT_SET_WINDOW_DRUM_BE32_OFFSET) == 12500);
}

static void test_drum_position_too_low_touches_neither_descriptor(void) {
  uint8_t scan[FT_SET_WINDOW_DESCRIPTOR_BYTES],
    end[FT_SET_WINDOW_DESCRIPTOR_BYTES];
  make_standard_preview(scan, end);
  CHECK(ft_extend_preview_for_holder_code(scan, end) == 0);
  ft_write_big_endian32(end, FT_SET_WINDOW_DRUM_BE32_OFFSET, 11999);
  CHECK(ft_extend_preview_for_holder_code(scan, end) == -1);
  CHECK(ft_read_big_endian32(scan, FT_SET_WINDOW_DRUM_BE32_OFFSET) == 12500);
  CHECK(ft_read_big_endian32(scan, FT_SET_WINDOW_LINES_BE32_OFFSET) == 5453);
  CHECK(ft_read_big_endian32(end, FT_SET_WINDOW_DRUM_BE32_OFFSET) == 11999);
}

static void test_code_text_round_trips(void) {
  char text[FT_HOLDER_CODE_TEXT_BYTES];
  ft_holder_code_outcome outcome = FT_HOLDER_CODE_NOT_TRIED;
  uint16_t code = 1;
  ft_format_holder_code(FT_HOLDER_CODE_FOUND, 0x770C, text);
  CHECK(strcmp(text, "770C") == 0);
  CHECK(ft_parse_holder_code(text, &outcome, &code));
  CHECK(outcome == FT_HOLDER_CODE_FOUND && code == 0x770C);
  ft_format_holder_code(FT_HOLDER_CODE_TOO_FEW_LINES, 0, text);
  CHECK(strcmp(text, "none") == 0);
  CHECK(ft_parse_holder_code(text, &outcome, &code));
  CHECK(outcome == FT_HOLDER_CODE_TOO_FEW_LINES && code == 0);
  ft_format_holder_code(FT_HOLDER_CODE_CONFLICT, 0, text);
  CHECK(strcmp(text, "unclear") == 0);
  CHECK(ft_parse_holder_code(text, &outcome, &code));
  CHECK(outcome == FT_HOLDER_CODE_CONFLICT);
  ft_format_holder_code(FT_HOLDER_CODE_NOT_TRIED, 0x770C, text);
  CHECK(strcmp(text, "") == 0);
}

static void test_code_text_keeps_leading_zeros(void) {
  char text[FT_HOLDER_CODE_TEXT_BYTES];
  ft_format_holder_code(FT_HOLDER_CODE_FOUND, 0x001F, text);
  CHECK(strcmp(text, "001F") == 0);
}

static void test_other_code_text_is_refused_and_untouched(void) {
  ft_holder_code_outcome outcome;
  uint16_t code;
  const char* bad[] = {"", "770c", "770", "770C0", "77G0", "None"};
  for(uint32_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    outcome = FT_HOLDER_CODE_FOUND;
    code = 7;
    CHECK(ft_parse_holder_code(bad[index], &outcome, &code) == false);
    CHECK(outcome == FT_HOLDER_CODE_FOUND && code == 7);
  }
}

static ft_holder_decision g_decision;
static void decide(const char* choice, ft_holder_code_outcome outcome,
                   uint16_t code) {
  memset(&g_decision, 'x', sizeof g_decision);
  ft_decide_holder(choice, outcome, code, &g_decision);
}

static void test_auto_takes_the_holder_the_barcode_names(void) {
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "24x217") == 0);
  CHECK(strcmp(g_decision.code, "770C") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
}

static void test_auto_notes_a_flexcolor_holder_we_do_not_support(void) {
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_FOUND, 0x7709);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "") == 0);
  CHECK(strcmp(g_decision.code, "7709") == 0);
  CHECK(strcmp(g_decision.note,
               "barcode 7709: FlexColor 60x120, not supported yet") == 0);
}

static void test_auto_notes_a_code_flexcolor_does_not_know_either(void) {
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_FOUND, 0x1234);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "") == 0);
  CHECK(strcmp(g_decision.note, "barcode 1234 unknown") == 0);
}

static void test_a_paired_code_whose_definition_is_invalid_says_so(void) {
  static const char BROKEN_24X217[] =
    "{\"label\": \"x\", \"ppi\": 525, \"end_mm\": 1890, \"width_mm\": 32}";
  ft_holder_file broken = {.name = "24x217.json",
                           .bytes = (const uint8_t*)BROKEN_24X217,
                           .length = sizeof BROKEN_24X217 - 1};
  CHECK(ft_load_holders(&broken, 1) == 0);
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "") == 0);
  CHECK(strcmp(g_decision.note,
               "barcode 770C is holder 24x217, but its definition is "
               "invalid") == 0);
  decide("3x6x6", FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.note,
               "the barcode reads 24x217, not the 3x6x6 picked") == 0);
  decide("24x217", FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.note, "") == 0);
  load_repo_holders();
}

static void test_auto_asks_for_a_pick_when_no_code_or_lines_disagree(void) {
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_TOO_FEW_LINES, 0);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "") == 0);
  CHECK(strcmp(g_decision.code, "none") == 0);
  CHECK(strcmp(g_decision.note,
               "no barcode read off the holder: pick the holder and scan "
               "again") == 0);
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_CONFLICT, 0);
  CHECK(strcmp(g_decision.code, "unclear") == 0);
  CHECK(strcmp(g_decision.note,
               "the barcode read differently on its lines: pick the holder "
               "and scan again") == 0);
}

static void test_auto_not_read_has_no_type_code_or_note(void) {
  decide(FT_HOLDER_AUTO, FT_HOLDER_CODE_NOT_TRIED, 0x770C);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "") == 0);
  CHECK(strcmp(g_decision.code, "") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
}

static void test_picked_holder_stands_with_a_note_when_the_code_differs(void) {
  decide("24x217", FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "24x217") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
  decide("24x217", FT_HOLDER_CODE_FOUND, 0x7709);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "24x217") == 0);
  CHECK(strcmp(g_decision.note,
               "barcode 7709: FlexColor 60x120, not the 24x217 picked") == 0);
  decide("24x217", FT_HOLDER_CODE_FOUND, 0x1234);
  CHECK(strcmp(g_decision.note,
               "barcode 1234 unknown, not the 24x217 picked") == 0);
}

static void test_picked_holder_notes_another_of_ours(void) {
  decide("36x24", FT_HOLDER_CODE_FOUND, 0x770C);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "36x24") == 0);
  CHECK(strcmp(g_decision.note,
               "the barcode reads 24x217, not the 36x24 picked") == 0);
}

static void test_picked_holder_says_nothing_when_no_code_is_read(void) {
  decide("24x217", FT_HOLDER_CODE_TOO_FEW_LINES, 0);
  CHECK(strcmp(g_decision.code, "none") == 0);
  CHECK(strcmp(g_decision.note, "") == 0);
  decide("24x217", FT_HOLDER_CODE_CONFLICT, 0);
  CHECK(strcmp(g_decision.note, "") == 0);
  decide("24x217", FT_HOLDER_CODE_NOT_TRIED, 0);
  CHECK(strcmp(g_decision.type_or_empty_until_picked, "24x217") == 0);
  CHECK(strcmp(g_decision.code, "") == 0);
}

static void test_pick_too_long_for_the_type_is_cut_and_terminated(void) {
  char longer[FT_HOLDER_TYPE_MAX + 8];
  memset(longer, 'h', sizeof longer - 1);
  longer[sizeof longer - 1] = 0;
  decide(longer, FT_HOLDER_CODE_NOT_TRIED, 0);
  CHECK(strlen(g_decision.type_or_empty_until_picked) ==
        FT_HOLDER_TYPE_MAX - 1);
}

int main(void) {
  load_repo_holders();
  test_code_text_round_trips();
  test_code_text_keeps_leading_zeros();
  test_other_code_text_is_refused_and_untouched();
  test_auto_takes_the_holder_the_barcode_names();
  test_auto_notes_a_flexcolor_holder_we_do_not_support();
  test_auto_notes_a_code_flexcolor_does_not_know_either();
  test_a_paired_code_whose_definition_is_invalid_says_so();
  test_auto_asks_for_a_pick_when_no_code_or_lines_disagree();
  test_auto_not_read_has_no_type_code_or_note();
  test_picked_holder_stands_with_a_note_when_the_code_differs();
  test_picked_holder_notes_another_of_ours();
  test_picked_holder_says_nothing_when_no_code_is_read();
  test_pick_too_long_for_the_type_is_cut_and_terminated();
  test_codes();
  test_reads_nominal_cells_elsewhere_across_with_noise();
  test_reads_cells_3_percent_small();
  test_cells_6_percent_small_are_a_wrong_slot_pair_not_the_code();
  test_open_closed_or_grey_lines_hold_no_code();
  test_code_0_is_never_read_as_a_frame_gap_looks_like_it();
  test_code_cut_by_the_line_end_is_not_read();
  test_line_whose_white_is_not_above_dark_is_not_read();
  test_opened_closed_cell_breaks_the_code();
  test_grey_data_cell_breaks_the_code();
  test_stray_slot_left_of_the_start_is_skipped();
  test_votes();
  test_zeroed_outcome_means_never_tried();
  test_names();
  test_older_codes_read_backwards_give_the_same_name();
  test_our_holders_by_code();
  test_standard_preview_starts_12000_steps_and_658_lines_early();
  test_drum_position_too_low_touches_neither_descriptor();
  test_lead_lines_follow_the_ppi();
  test_lead_and_body_never_pass_the_holder_end_from_the_real_start();
  test_a_266_ppi_preview_starts_12000_steps_and_334_lines_early();
  return TEST_DONE();
}
