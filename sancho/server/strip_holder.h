/* SPDX-License-Identifier: GPL-2.0-or-later */
/* After a strip's preview: what the holder's barcode said, into the
 * strip's strip.scan (the landing page's choices), which ftwebd alone
 * writes. The page picks a holder or "auto" (POST /api/strips):
 *   holder = <name>       the holder: the pick, or for "auto" the one
 *                         the barcode named (stays "auto" when it named
 *                         none Sancho knows)
 *   holder_choice = ...   the pick as made ("auto" or a name), so a
 *                         second preview decides from it again
 *   holder_code = 770C    the code read (hex), "none" or "unclear"
 *   holder_note = ...     only when the page should say something: the
 *                         barcode disagrees with the pick, or "auto"
 *                         found no holder ("barcode 7706: FlexColor
 *                         36x24x5, not supported yet", "barcode 1234
 *                         unknown") */
#ifndef STRIP_HOLDER_H
#define STRIP_HOLDER_H

#include <stddef.h>
#include <stdint.h>

#include "sc_run.h"

/* the page's "let the barcode say" pick */
#define STRIP_HOLDER_AUTO "auto"
/* strip.scan at its longest */
#define STRIP_HOLDER_TEXT_MAX 1024

/* strip.scan's text scan_text with result's reading put in (the keys
 * above; every other line kept as it is) into text, capacity bytes;
 * text and scan_text must not overlap.
 * Returns 0, or -1 when result read nothing (not a preview, text
 * untouched), scan_text has no holder line, or the text does not fit. */
int32_t strip_holder_update(const char* scan_text, const sc_scan_result* result,
                            char* text, size_t capacity);

/* strip_holder_update on the strip.scan at scan_path, written back whole
 * (task_write_file). Returns 0, or -1 (nothing read, or nothing to put
 * in, or the file not written). */
int32_t strip_holder_record(const char* scan_path,
                            const sc_scan_result* result);

#endif
