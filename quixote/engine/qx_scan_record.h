/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_scan_record: the open scan's record (scan.json, qx_scan.h) as the
 * review makes and changes it: a new scan's record, its frames' entries
 * (made with their defaults, kept in order of number), the records of a
 * frame's DNG, JPEG and focus, and the page's maps read back from it.
 * The page keeps the record object and writes it (library.js); each
 * change here takes the frames' JSON text and gives back the new one,
 * so the page's JSON.stringify of the record is what it was when the
 * page changed the objects itself.
 *
 * A member the page's JSON lacks (undefined there) stays out of what is
 * made, as JSON.stringify leaves out what is undefined. "Truthy" below
 * is JS's: not null, false, 0, "" or missing. */
#ifndef QX_SCAN_RECORD_H
#define QX_SCAN_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* A new scan's record (SCAN on the landing). args (JSON, length bytes):
 * {"created": [year, month, day, hours, minutes, seconds] (local time),
 * "sancho": Sancho's version, "holder": the holder picked, "ppi",
 * "jpeg", "stock"}; libft: the engine's version. -> a new JSON text
 * (malloc'd: free it): the record, schema QX_SCAN_SCHEMA, created as
 * "YYYY-MM-DDTHH:MM:SS", the rest empty. NULL with error said. */
char* qx_scan_record_new(const char* args, size_t length, const char* libft,
                         ft_err* error);

/* The scan's frames (JSON array, frames_length bytes) changed by change
 * (JSON, change_length bytes; its "op" says which):
 *  - "sync" {frames: [{n, decision, ppi, peek, dust, detail, print:
 *    {name, cmyd, rotate} (only once the print is read)}], film:
 *    {emulsion, paper} | null}: the page's maps into the entries
 *    (decision "pending" and ppi null when not truthy, name "" too)
 *  - "prune" {keep: [n]}: an entry of another number goes unless it
 *    holds a file's record (raw, out truthy, failed not null)
 *  - "focus" {frames: [n], offset, scale, source, sweep, stats}: each
 *    frame's focus (stats "" when not truthy)
 *  - "stats" {frames: [n], stats}: onto each frame's focus it has
 *  - "failed" {n, why}: the frame's DNG failed
 *  - "raw" {n, base, bytes, sha256, task, boot}: the frame's DNG
 *    (raw/<base>.dng) written, failed null
 *  - "out" {n, out, existing}: the frame's JPEG record (existing true:
 *    only an entry already there)
 * An entry missing is made with its defaults, the frames then in order
 * of n. -> a new JSON text (malloc'd: free it): {"frames": [...],
 * "gone": [files the scan names no more: a rescan's older DNG, JPEG and
 * thumb], "film": whether a film came, "stock", "look"}. NULL with error
 * said. */
char* qx_scan_record_change(const char* frames, size_t frames_length,
                            const char* change, size_t change_length,
                            ft_err* error);

/* A frame's JPEG record (frames[].out) as its writer opens it. args
 * (JSON): {"base", "libft", "stock", "look", "cmyd", "rotate",
 * "detail"} -> a new JSON text (malloc'd): {"file": "out/<base>.jpg",
 * "thumb": "out/thumbs/<base>.jpg", libft, stock, look, cmyd, rotate,
 * "dust": false, detail}. NULL with error said. */
char* qx_scan_record_out(const char* args, size_t length, ft_err* error);

/* The scan's frames (JSON array) read back for the page -> a new JSON
 * text (malloc'd): {"dec", "ppi", "peek", "dust", "detail"} (each keyed
 * by the frame's number: its decision; its ppi and peek when not null;
 * true when its dust removal is on; a copy of its detail), "ledger":
 * [[boot, task, n]] for each frame with a DNG, "failed": [n] (failed not
 * null), "landed": [n] (a DNG and not failed, ascending). NULL with
 * error said. */
char* qx_scan_record_decode(const char* frames, size_t length, ft_err* error);

/* One frame's print as the scan holds it. */
typedef struct qx_scan_record_print_frame {
  /* its number (as the page's int32 call takes it) */
  int32_t n;
  /* whether a click is not 0: the clicks are set */
  bool has_clicks;
  /* C, M, Y, D clicks */
  int32_t cmyd[4];
  /* whether its turn is truthy: the turn is set */
  bool has_rotate;
  /* its turn, degrees */
  int32_t rotate;
  /* its name (NUL-terminated); NULL: none to set */
  char* name;
} qx_scan_record_print_frame;

/* The engine's print as a scan's record has it, in the order the page
 * set it: the stock's new print, its paper, each frame's clicks, turn
 * and name. */
typedef struct qx_scan_record_print {
  /* the stock (NUL-terminated; "" when the record has none) */
  char* stock;
  /* the paper; NULL: the stock's own print */
  char* look;
  /* the frames, in the record's order */
  qx_scan_record_print_frame* frames;
  /* how many frames */
  size_t frame_count;
} qx_scan_record_print;

/* A record's JSON text (length bytes) -> *print (free it with
 * qx_scan_record_print_free). Returns 0, or -1 with error said. */
int qx_scan_record_print_read(const char* scan, size_t length,
                              qx_scan_record_print* print, ft_err* error);

/* What qx_scan_record_print_read allocated in print, freed. */
void qx_scan_record_print_free(qx_scan_record_print* print);

#endif
