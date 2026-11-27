/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The holder's barcode: a row of slots at the holder's loading end that
 * says which holder it is. FlexColor reads it on its newer scanners
 * (notes/recon/holder-id-barcode.md); this reads it from the first lines
 * of the standard preview, which starts FT_HOLDER_CODE_DRUM_STEPS earlier
 * than FlexColor's window for that.
 *
 * Across the holder the code is 33 cells of 0.8 mm. Cells 0 and 32 are
 * open slots (start and stop), every odd cell is closed (holder), and the
 * 15 even cells 2..30 are the data bits: an open slot is a 1. Bit 14 is
 * cell 2 (the lowest pixel), bit 0 is cell 30. There is no checksum:
 * the fixed open/closed pattern is the only check, so a reading is
 * trusted only when many lines agree (ft_get_holder_code_outcome). Code
 * 0 (no data slot) is never read: any two bright things 32 cells apart
 * look like it (a frame gap does), and no holder carries it. */
#ifndef FT_HOLDER_CODE_H
#define FT_HOLDER_CODE_H

#include <stdbool.h>
#include <stdint.h>

/* cells across the code: start, 15 data cells with a closed cell after
 * each, closed cell, stop */
#define FT_HOLDER_CODE_CELLS 33
/* data bits in a code */
#define FT_HOLDER_CODE_BITS 15
/* one cell across, nominal (FlexColor's 0.08 cm); measured 0.79 mm */
#define FT_HOLDER_CODE_CELL_MM 0.8

/* How much earlier the preview starts to see the code: drum steps taken
 * off the descriptor's drum position, and the lines that adds before
 * FlexColor's first line. Measured on the scanner, 2026-11-18: 12000
 * steps put FlexColor's line 0 at 656..659 lines into the scan (creep
 * between runs), and the code at lines 38..121 of it. */
#define FT_HOLDER_CODE_DRUM_STEPS 12000
#define FT_HOLDER_CODE_LEAD_LINES 658

/* lines that must agree before a code is trusted (the code spans ~84
 * lines at 525 ppi) */
#define FT_HOLDER_CODE_MIN_LINES 8

/* What reading a holder's code gave. FT_HOLDER_CODE_NOT_READ is 0, so a
 * zeroed result means "never tried". */
typedef enum ft_holder_code_outcome {
  /* not tried: not a standard preview */
  FT_HOLDER_CODE_NOT_READ = 0,
  /* enough lines agreed on one code */
  FT_HOLDER_CODE_FOUND,
  /* too few lines held a code: no barcode, or not readable */
  FT_HOLDER_CODE_NO_CODE,
  /* lines held different codes */
  FT_HOLDER_CODE_CONFLICT
} ft_holder_code_outcome;

/* The lines' readings so far (ft_count_holder_code_line). Zero it to
 * start. */
typedef struct ft_holder_code_votes {
  /* the first code a line held */
  uint16_t code;
  /* lines that held code */
  uint32_t matching_lines;
  /* lines that held another code */
  uint32_t other_lines;
} ft_holder_code_votes;

/* Reads the code from one scan line.
 * green        the line's green counts, pixel_count of them
 * dark, white  each pixel's dark and white calibration level (counts)
 * ppi          output pixels per inch across
 * code         receives the 15-bit code when one is found
 * A pixel is open above 3/4 of the way from dark to white and closed
 * below 3/8 (FlexColor's levels); a pixel whose white is not above its
 * dark counts as neither. Returns true with *code, or false (no code on
 * this line; *code untouched). */
bool ft_read_holder_code_line(const uint16_t* green, const uint16_t* dark,
                              const uint16_t* white, uint32_t pixel_count,
                              double ppi, uint16_t* code);

/* Adds one line's reading to votes: found with its code, or not found. */
void ft_count_holder_code_line(ft_holder_code_votes* votes, bool found,
                               uint16_t code);

/* What the lines in votes say: FT_HOLDER_CODE_FOUND with *code when at
 * least FT_HOLDER_CODE_MIN_LINES lines held one code and none another;
 * FT_HOLDER_CODE_CONFLICT when lines held different codes;
 * FT_HOLDER_CODE_NO_CODE otherwise (*code untouched then). */
ft_holder_code_outcome ft_get_holder_code_outcome(
  const ft_holder_code_votes* votes, uint16_t* code);

/* FlexColor's name for the holder with this code ("24x36x6", "60x120"),
 * from its holder table; codes FlexColor accepts read backwards give the
 * same name. Returns NULL when FlexColor does not know the code. */
const char* ft_find_flexcolor_holder_name(uint16_t code);

/* Moves a standard preview to start FT_HOLDER_CODE_DRUM_STEPS earlier
 * on the holder: both its SET WINDOW descriptors (FT_DESCRIPTOR_BYTES)
 * get the drum position, and scan reads FT_HOLDER_CODE_LEAD_LINES more
 * lines, so it ends where it did (end's lines are left alone).
 * Returns 0, or -1 (both untouched) when a drum position is below
 * FT_HOLDER_CODE_DRUM_STEPS. */
int32_t ft_extend_preview_for_holder_code(uint8_t* scan, uint8_t* end);

/* the landing page's pick that lets the barcode say which holder it is */
#define FT_HOLDER_AUTO "auto"
/* a code as text (ft_format_holder_code), NUL included: "770C", "none",
 * "unclear" */
#define FT_HOLDER_CODE_TEXT_MAX 8
/* a holder type (ft_holder's name) in a decision, NUL included */
#define FT_HOLDER_TYPE_MAX 32
/* a decision's note, NUL included */
#define FT_HOLDER_NOTE_MAX 200

/* The code as the preview's END record (Sancho) and scan.json say it:
 * four upper-case hex digits for FT_HOLDER_CODE_FOUND ("770C"), "none"
 * for FT_HOLDER_CODE_NO_CODE, "unclear" for FT_HOLDER_CODE_CONFLICT, ""
 * for FT_HOLDER_CODE_NOT_READ (then nothing is sent). */
void ft_format_holder_code(ft_holder_code_outcome outcome, uint16_t code,
                           char text[FT_HOLDER_CODE_TEXT_MAX]);

/* Reads text as ft_format_holder_code writes it into *outcome and *code
 * (0 unless found). Returns false, both untouched, for any other text
 * ("" included: a code not read is never sent). */
bool ft_parse_holder_code(const char* text, ft_holder_code_outcome* outcome,
                          uint16_t* code);

/* What the preview's barcode decides (the page's, after the preview's
 * END; Sancho only reads the code). */
typedef struct ft_holder_decision {
  /* the holder type: the pick, or for FT_HOLDER_AUTO the one the
   * barcode named; "" when the pick was FT_HOLDER_AUTO and the barcode
   * named no holder we have (planning then waits for a pick) */
  char type[FT_HOLDER_TYPE_MAX];
  /* the code as read (ft_format_holder_code); "" when not read */
  char code[FT_HOLDER_CODE_TEXT_MAX];
  /* what the page should say: the barcode disagrees with the pick, or
   * FT_HOLDER_AUTO found no holder ("barcode 7706: FlexColor 36x24x5,
   * not supported yet", "barcode 1234 unknown"); "" when nothing */
  char note[FT_HOLDER_NOTE_MAX];
} ft_holder_decision;

/* Decides the holder from the pick and the preview's reading.
 * choice    the landing page's pick: a holder type or FT_HOLDER_AUTO
 *           (cut to FT_HOLDER_TYPE_MAX - 1 characters)
 * outcome   the reading (FT_HOLDER_CODE_NOT_READ: the pick stands, no
 *           code, no note)
 * code      the code read (FT_HOLDER_CODE_FOUND only)
 * decision  receives the holder type, the code's text and the note. */
void ft_decide_holder(const char* choice, ft_holder_code_outcome outcome,
                      uint16_t code, ft_holder_decision* decision);

#endif
