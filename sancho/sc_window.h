/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_WINDOW_H
#define SC_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_progress.h"
#include "sancho.h"
#include "sc_run.h"

/* One scan window: checked, turned into descriptor fields with integer
 * arithmetic only, then scanned through sc_run_scan into the caller's
 * sinks. A window comes in micrometres (Quixote plans in mm and rounds);
 * Sancho alone knows the optics. The scanner commands are exactly those
 * ft's crop, detail pass and standard preview sent (test/test_window.c
 * replays them against CDB logs captured from ft). */

/* micrometres per inch: a window's unit against its ppi */
#define SC_UM_PER_INCH 25400
/* the holder's crop area in um (sc_safety.h's SC_CROP_X/Y_MAX_MM) */
#define SC_WINDOW_X_MAX_UM 32000
#define SC_WINDOW_Y_MAX_UM 231000
/* the window's ppi range (sc_check_crop's) */
#define SC_WINDOW_PPI_MIN 525
#define SC_WINDOW_PPI_MAX 6300

/* What a scan of a window came to. The numbers are ft's old ones
 * (0 ok, 1 failed, CROP_REFUSED 2), so no caller changes meaning. */
typedef enum {
  /* every wanted line arrived */
  SC_WINDOW_SCANNED = 0,
  /* the scan started and failed (or was aborted) */
  SC_WINDOW_FAILED = 1,
  /* a check refused it before any command went out */
  SC_WINDOW_REFUSED = 2
} sc_window_outcome;

/* Told about a scan's progress (FT_PROGRESS_CALIBRATION and
 * FT_PROGRESS_LINES only, here); the caller formats it
 * (ft_format_progress) if it wants a line. */
typedef void sc_progress_function(void* context, const ft_progress* event);

/* What every scan of one task shares: what ft kept in globals before
 * (g_abort, g_lamp, g_first_hold, g_lens, the sinks, cli_pg_lines). */
typedef struct sc_task_context {
  /* set (another thread, or ft's Ctrl+C): a running scan stops reading
   * and fails, and no new scan starts; NULL: never */
  volatile int* abort;
  /* lamp level 0..255; < 0 keeps the descriptor's; > 255 is refused
   * (the byte would wrap, and 0 there keeps the level) */
  int32_t lamp;
  /* the least hold of this process's first scan (a cold lamp) */
  uint32_t first_hold_ms;
  /* the --probe / --stall hooks apply to the image flood */
  bool image_hooks_on;
  /* the scan reuses an earlier scan's calibration (sc_scan_request's
   * is_calibration_reused: a focus search's crops after its first) */
  bool is_calibration_reused;
  /* the focus curve: a window's CCD/lens pair at ppi x bin, and the
   * standard preview's (the caller reads focus.txt; Sancho only
   * evaluates it) */
  const ft_lens* lens;
  /* where the data goes (sc_run.h); report, report_context and probe
   * may be empty */
  const sc_scan_sinks* sinks;
  /* told every 50 kept lines and at each flood's last:
   * FT_PROGRESS_CALIBRATION in the calibration floods (200, then 50
   * lines), FT_PROGRESS_LINES in the image flood; NULL: none */
  sc_progress_function* progress;
  /* handed to progress */
  void* progress_context;
  /* what the scans say; NULL: silent */
  sc_message_function* message;
} sc_task_context;

/* A window as a task carries it. */
typedef struct sc_window {
  /* across the holder: start and width, um */
  int32_t x_um, w_um;
  /* along the holder: start and length, um */
  int32_t y_um, h_um;
  /* output pixels per inch, along and across */
  int32_t ppi;
  /* CCD pixels per output pixel; 0: the fastest for the ppi */
  int32_t bin;
  /* optics steps added to the focus curve's CCD and lens (tandem) */
  int64_t focus_offset;
} sc_window;

/* The descriptor fields one synthesized scan sends (the 2000 ppi crop
 * template with only these replaced). */
typedef struct sc_window_fields {
  /* @10: ppi x 10000 */
  uint32_t resolution;
  /* @51: CCD pixels summed per output pixel (@55 = 12 / bin) */
  uint32_t bin;
  /* @14: first output pixel across; @18: first line along */
  uint32_t first_pixel, first_line;
  /* @22: output pixels per line; @26: lines */
  uint32_t pixels, lines;
  /* @56 / @60: CCD and lens positions, motor steps */
  int64_t ccd, lens;
} sc_window_fields;

/* One synthesized scan as a caller hands it over. */
typedef struct sc_fields_scan {
  /* names the scan in the messages ("crop", "detail", ...) */
  const char* name;
  /* one line about it */
  const char* what;
  /* the descriptor fields */
  sc_window_fields fields;
  /* image lines to read; <= 0: the whole window */
  int64_t keep_lines;
  /* hold before the calibration lines */
  uint32_t hold_ms;
} sc_fields_scan;

/* Checks a window and works out its descriptor fields, in
 * sc_check_crop's order: ppi SC_WINDOW_PPI_MIN..MAX, inside the holder's
 * crop area, a usable bin (0: the fastest), the line fits one ReadExt,
 * the focus curve knows ppi x bin, the CCD/lens pair with focus_offset
 * added is safe (sc_are_positions_ok), the window stays on the CCD; then
 * the integer fields themselves: on the CCD and inside the holder.
 * Integer arithmetic only for the geometry (64-bit intermediates); the
 * focus curve and the bin choice are libft's.
 * window   the window
 * lens     the focus curve
 * fields   receives the fields (untouched on a refusal)
 * message  told why it refused; NULL: silent
 * Returns 0, or -1 (said why). Sends nothing. */
int32_t sc_plan_window(const sc_window* window, const ft_lens* lens,
                       sc_window_fields* fields, sc_message_function* message);

/* One scan request through sc_run_scan, with the context's abort flag,
 * lamp, first hold, hooks, sinks and progress. Refuses to start (says
 * "interrupted: not starting another scan") once *context->abort is
 * set, or when the context's lamp is above 255. result is zeroed first.
 * UNCHECKED: the descriptor bytes and request->ccd/lens go out as given
 * (ccd < 0 keeps the descriptor's pair; sc_run_scan checks only the
 * holder end, for start_line >= 0). Only for a captured template (ft's
 * presets, sc_scan_preview) or bytes already checked (sc_scan_fields);
 * anything synthesized goes through sc_scan_fields or sc_scan_window.
 * Returns sc_run_scan's answer: 0, or -1. */
int32_t sc_scan_descriptor(const sc_scan_request* request,
                           const sc_task_context* context,
                           sc_scan_result* result);

/* One synthesized scan: the 2000 ppi crop template with the fields
 * written in, its end descriptor (bytes 8..52 zeroed), the descriptor
 * shown in a message, then sc_scan_descriptor at the fields' CCD/lens.
 * Before anything is sent it refuses (says why) a lamp above 255, a bin
 * other than 1, 2, 3, 4, 6, 12, 0 pixels, 0 lines, a line longer than
 * one ReadExt, and a CCD/lens pair sc_are_positions_ok refuses (also a
 * negative one: here it never means "keep"). The window's place on the
 * CCD and in the holder is the caller's: sc_plan_window, or ft's
 * sc_check_crop.
 * Returns 0, or -1 (refused or failed). */
int32_t sc_scan_fields(const sc_fields_scan* scan,
                       const sc_task_context* context, sc_scan_result* result);

/* One window: sc_plan_window, then sc_scan_fields as a "crop".
 * keep_lines  image lines to read; <= 0: the whole window
 * hold_ms     hold before the calibration lines
 * Returns SC_WINDOW_REFUSED (nothing sent), SC_WINDOW_FAILED or
 * SC_WINDOW_SCANNED. */
sc_window_outcome sc_scan_window(const sc_window* window, int64_t keep_lines,
                                 uint32_t hold_ms,
                                 const sc_task_context* context,
                                 sc_scan_result* result);

/* The whole-holder strip preview: FlexColor's captured 525 ppi
 * descriptor with only its CCD/lens moved to the focus curve at the 6300
 * optics (ft_build_standard_preview_descriptor), as ft frames scans it.
 * It starts FT_HOLDER_CODE_LEAD_LINES early, on the holder's barcode
 * (ft_extend_preview_for_holder_code): those lines are read for the code
 * (result->holder_code_outcome, result->holder_code) and kept from the
 * sinks, which see the stock preview line for line; result's geometry
 * is the stock preview's too. The progress counts the lead's lines (they
 * take the time). Not reentrant (one preview at a time).
 * Returns SC_WINDOW_REFUSED (no focus at 6300, or an unsafe pair;
 * nothing sent), SC_WINDOW_FAILED or SC_WINDOW_SCANNED. */
sc_window_outcome sc_scan_preview(int64_t keep_lines, uint32_t hold_ms,
                                  const sc_task_context* context,
                                  sc_scan_result* result);

#endif
