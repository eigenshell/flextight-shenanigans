/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The standard preview reads the holder's barcode from lines before
 * FlexColor's window (ft_holder_code.h). This filter sits between that
 * scan and its sinks: it reads the code from the green of the first
 * FT_HOLDER_CODE_LEAD_LINES image lines and keeps them, and the scan's
 * geometry, from the sinks, so they get the stock preview, line for
 * line. */
#ifndef SC_HOLDER_CODE_H
#define SC_HOLDER_CODE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_holder_code.h"
#include "ft_preview.h"
#include "sc_run.h"

/* One preview's filter. Set it up with sc_start_holder_code_filter, scan
 * with its sinks, then read it (sc_finish_holder_code_filter). */
typedef struct sc_holder_code_filter {
  /* the caller's sinks, which get the stock preview */
  const sc_scan_sinks* downstream;
  /* the sinks to hand the scan */
  sc_scan_sinks sinks;
  /* output pixels per inch across */
  double ppi;
  /* each pixel's green over the dark, then the white calibration lines */
  uint32_t dark_sums[FT_PREVIEW_PIXEL_COUNT];
  uint32_t white_sums[FT_PREVIEW_PIXEL_COUNT];
  /* their means, once the calibration is over */
  uint16_t dark[FT_PREVIEW_PIXEL_COUNT];
  uint16_t white[FT_PREVIEW_PIXEL_COUNT];
  /* one image line's green */
  uint16_t green[FT_PREVIEW_PIXEL_COUNT];
  /* calibration and image lines seen so far */
  uint32_t calibration_lines;
  int64_t image_lines;
  /* pixels per line (block length / 6); 0 until the calibration starts.
   * A line wider than FT_PREVIEW_PIXEL_COUNT is not read */
  uint32_t pixel_count;
  /* the lead lines' readings */
  ft_holder_code_votes votes;
} sc_holder_code_filter;

/* Sets filter up in front of downstream (kept, not copied: it must
 * outlive the scan). Every sink downstream has is passed on; its report
 * and calibration_report get downstream's report_context. */
void sc_start_holder_code_filter(sc_holder_code_filter* filter,
                                 const sc_scan_sinks* downstream, double ppi);

/* After the scan: result's geometry set back to the stock preview's (the
 * descriptor's drum position and lines, the window's, wanted and kept
 * lines without the lead) and what the lead lines said put in
 * result->holder_code_outcome and result->holder_code. A scan that
 * stopped inside the lead counts the lines it got (often too few). */
void sc_finish_holder_code_filter(const sc_holder_code_filter* filter,
                                  sc_scan_result* result);

#endif
