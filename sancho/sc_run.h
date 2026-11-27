/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_RUN_H
#define SC_RUN_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_holder_code.h"
#include "ft_progress.h"
#include "sancho.h"
#include "sc_commands.h"
#include "sc_stream.h"

/* One whole scan, as FlexColor does it for previews, crops and each 3f
 * frame (sessions 5-6): page burst -> Faul Pixs table -> scan descriptor
 * -> hold (FlexColor 0.8-8 s warm, 32 s cold) -> 200 calibration lines ->
 * carriage move -> 50 lines -> move to the start line -> line flood ->
 * end descriptor x2. Sancho sends every command; the caller gets the
 * data through its sinks (sc_scan_sinks) and keeps it wherever it likes
 * (files, RAM, a socket).
 *
 * The 250 calibration lines are reference data for the HOST: FlexColor's
 * CCalibrateLineHandler/CLineHandlerCorrection build the per-pixel
 * correction from them (the scanner does not correct the CCD). */

/* FlexColor's captured scan setups: each a scan descriptor and the end
 * descriptor FlexColor sent after it. */
typedef enum {
  /* session 5 seq 73: the 525 ppi preview, whole holder */
  SC_TEMPLATE_PREVIEW,
  /* session 6 seq 64676: a 2000 ppi crop (the synthesized scans' base) */
  SC_TEMPLATE_2000,
  /* session 6 seq 225620: a 1000 ppi crop */
  SC_TEMPLATE_1000,
  /* session 6 seq 265806: 3f strip frame 1 of 6, 630 ppi */
  SC_TEMPLATE_3F
} sc_scan_template;

/* Copies one captured setup: its scan descriptor into scan, its end
 * descriptor into end (SC_WINDOW_LENGTH bytes each). Sends nothing. */
void sc_copy_scan_template(sc_scan_template which,
                           uint8_t scan[SC_WINDOW_LENGTH],
                           uint8_t end[SC_WINDOW_LENGTH]);

/* Told about a scan's progress (FT_PROGRESS_CALIBRATION and
 * FT_PROGRESS_LINES only, here); the caller formats it
 * (ft_format_progress) if it wants a line. */
typedef void sc_progress_function(void* context, const ft_progress* event);

/* What to scan. */
typedef struct sc_scan_request {
  /* names the scan in the messages ("preview", "crop", ...) */
  const char* name;
  /* one line about it, shown under the name */
  const char* what;
  /* the scan descriptor and its end descriptor (SC_WINDOW_LENGTH bytes
   * each); copied, never changed */
  const uint8_t* scan;
  const uint8_t* end;
  /* CCD/lens positions (-p); ccd < 0 keeps the descriptor's pair */
  int64_t ccd, lens;
  /* lamp level 0..255 (-l); < 0 keeps the descriptor's. When ccd or lamp
   * is set, the end descriptor is made from the scan descriptor
   * (sc_apply_scan_overrides) instead of taken from end */
  int32_t lamp;
  /* first line along the strip (only @18 changes, exactly as between
   * FlexColor's 3f frames); < 0 keeps the descriptor's */
  int64_t start_line;
  /* image lines to read (stops with the end descriptor after them, as
   * FlexColor's Stop does); <= 0 or more than the window: the window */
  int64_t wanted_lines;
  /* hold before the calibration lines, from the scan descriptor on */
  uint32_t hold_ms;
  /* the least hold of this process's first scan (a cold lamp) */
  uint32_t first_hold_ms;
  /* the calibration lines of an earlier scan of the same window serve
   * this one (a focus search's crops after its first: spec 2026-11-25
   * Part B). The descriptor's calibration total (@52) goes out as
   * SC_RUN_NO_CALIBRATION_MOVING: no calibration lines, the drum moves
   * and scans, and the scan ends only on the end descriptor (firmware
   * walkthrough 2026-10-19, section 3). The scanner then reports busy
   * the whole scan, and its line ring serves the lines of the drum's
   * home and seek until it starts scanning (S36: S32 resets the ring), so
   * the run polls its state (INQUIRY byte 0x35) for up to
   * SC_RUN_SEEK_TIMEOUT_MS first, then drops the lead lines the firmware
   * keeps without a calibration (sc_run_lead_lines). The end descriptor
   * goes out as captured. */
  bool is_calibration_reused;
  /* set (Ctrl+C): the flood stops reading and the scan fails */
  volatile int* abort;
  /* told every SC_RUN_PROGRESS_LINES kept lines and at each flood's
   * last: FT_PROGRESS_CALIBRATION in the calibration floods (200, then
   * 50 lines), FT_PROGRESS_LINES in the image flood; NULL: none */
  sc_progress_function* progress;
  /* handed to progress */
  void* progress_context;
} sc_scan_request;

/* Takes the Faul Pixs table (the defective CCD pixels, length bytes)
 * read after the page burst. */
typedef void sc_table_sink(void* context, const uint8_t* table,
                           uint32_t length);

/* One step of the caller's own (opening a file, starting a worker): 0
 * goes on, anything else stops the scan with the end descriptor x2. */
typedef int32_t sc_scan_step(void* context);

/* Tells the caller a batch of lines is over (closing a file). */
typedef void sc_scan_close(void* context);

/* Before the image flood: lines full lines of block_length bytes will
 * follow. 0 goes on, anything else stops the scan with the end
 * descriptor x2. */
typedef int32_t sc_image_begin(void* context, int64_t lines,
                               uint16_t block_length);

/* After the image flood, before the end descriptor: kept of wanted lines
 * of block_length bytes arrived. */
typedef void sc_image_end(void* context, int64_t kept, int64_t wanted,
                          uint16_t block_length);

/* the calibration lines every scan sends: 200 dark, then 50 white */
#define SC_RUN_CALIBRATION_LINES 250
/* a flood's progress comes every this many kept lines */
#define SC_RUN_PROGRESS_LINES 50
/* the descriptor's calibration total, a big-endian u16 (FlexColor: 230,
 * of which @82 are dark lines); and the value for a scan with none whose
 * drum moves (firmware walkthrough 2026-10-19: <= 9 holds the drum, 10
 * scans with no calibration and no line limit, > 10 calibrates) */
#define SC_RUN_CALIBRATION_TOTAL_OFFSET 52
#define SC_RUN_NO_CALIBRATION_MOVING 10
/* a scan with no calibration: the longest wait for it to scan, the
 * drum's home and seek (~10 s at 6300 seen) with margin */
#define SC_RUN_SEEK_TIMEOUT_MS 60000

/* The lines before the window's first one that a scan with a calibration
 * total of 20 or less keeps: the firmware seeks to its lead, 2 x 12 / bin
 * lines before the window, and drops them only after a calibration
 * (walkthrough S10 75b6, S36 @574e). 0 for bin 0. */
int64_t sc_run_lead_lines(uint8_t bin);

struct sc_scan_result;

/* Before anything is sent: the scan's descriptor as it will go out (the
 * start line in), and result's geometry (resolution, pixels,
 * window_lines, block_length, wanted_lines) filled. 0 goes on, anything
 * else stops the scan (nothing was sent). */
typedef int32_t sc_scan_begin(void* context, const uint8_t* descriptor,
                              const struct sc_scan_result* result);

/* Where a scan's data goes. Every function gets context. Called in this
 * order, each at most once (the line sinks once per line):
 *   scan_begin         before the page burst (NULL: none)
 *   faulty_pixels      after the page burst, unless the table's read
 *                      failed (the scan goes on either way)
 *   calibration_begin  after the hold; failing stops the scan
 *   calibration_line   each of the 250 calibration lines (200, then 50)
 *   calibration_end    once calibration_begin went through, when the
 *                      calibration lines are over or failed
 *   image_begin        at the start line; failing stops the scan
 *   image_line         each image line
 *   image_end          after the image flood, before its end descriptor
 * hook runs inside the image flood (sc_flood_hook); NULL: none. */
typedef struct sc_scan_sinks {
  /* handed to every function below */
  void* context;
  sc_table_sink* faulty_pixels;
  sc_scan_step* calibration_begin;
  sc_line_sink* calibration_line;
  sc_scan_close* calibration_end;
  sc_image_begin* image_begin;
  sc_line_sink* image_line;
  sc_image_end* image_end;
  sc_flood_hook* hook;
  /* NULL: none */
  sc_scan_begin* scan_begin;
} sc_scan_sinks;

/* What a scan did, for the caller's own records (e.g. a .txt). */
typedef struct sc_scan_result {
  /* the scan descriptor as the scanner left it after the SetWindow (it
   * overlays status into the descriptor it was sent) */
  uint8_t window[SC_WINDOW_LENGTH];
  /* from the descriptor as sent: resolution field (ppi x 10000), pixels
   * per line and the window's lines */
  uint32_t resolution, pixels, window_lines;
  /* bytes per line (6 per pixel) */
  uint16_t block_length;
  /* the image lines it asked for (after the drum-travel cap) and kept */
  int64_t wanted_lines, kept_lines;
  /* true once the image flood ran (its end descriptor went out after it) */
  bool image_read;
  /* the holder's barcode, read by the standard preview
   * (sc_scan_preview; FT_HOLDER_CODE_NOT_READ for every other scan),
   * and the code when FT_HOLDER_CODE_FOUND (else 0) */
  ft_holder_code_outcome holder_code_outcome;
  uint16_t holder_code;
} sc_scan_result;

/* Runs one scan (see the top of this file) on the open scanner. Checks
 * first, before it sends anything: the window must end inside the holder
 * (sc_check_holder_end), and it never reads more lines than the window
 * has (sc_cap_lines). Every failure after the scan descriptor went out
 * sends the end descriptor x2, except a failed scan descriptor itself.
 * request  what to scan
 * sinks    where the data goes (all functions but scan_begin and hook
 *          needed)
 * result   filled in as the scan goes (zeroed first)
 * message  what the scan says (progress, problems); NULL: silent
 * Returns 0 when all wanted image lines arrived, -1 otherwise. */
int32_t sc_run_scan(const sc_scan_request* request, const sc_scan_sinks* sinks,
                    sc_scan_result* result, sc_message_function* message);

#endif
