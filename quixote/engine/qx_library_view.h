/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_library_view: the library as the page shows it. Card C's words and
 * buttons (output.js), the viewer's words, tiles and render checks
 * (viewer.js), the editor's panel, fit and save (editor.js), and the
 * parts of library.js's scanLook and scanName that need no folder.
 *
 * Each call takes one JSON text the page made (JSON.stringify of its
 * objects) and gives a new JSON text (malloc'd: free it), or NULL with
 * error filled: the input is not JSON, or memory ran out. Strings are
 * joined as JS joins them (String(n) for a number), so the page shows the
 * very words it showed before. Browser tier: the heap and formatting
 * into buffers, no files. */
#ifndef QX_LIBRARY_VIEW_H
#define QX_LIBRARY_VIEW_H

#include <stddef.h>

#include "ft.h"

/* the words for a browser without the folder write API (library.js's
 * LIB_NO_API says the same; tests/test_ftweb.py checks they agree) */
#define QX_LIBRARY_VIEW_NO_API                                               \
  "this browser cannot keep a library: it has no folder write API (the "     \
  "browser feature that lets a page read and write a folder you pick). Use " \
  "Chrome, Edge, or Chrome on Android"

/* The library's words (output.js outShow, viewer.js vwLibWords).
 * In: {"api": the browser has showDirectoryPicker, "dir": the folder's
 * name (null: none chosen), "perm", "state", "why": library.js's lib,
 * "said": the last click's outcome ("" none), "said_bad": it failed}.
 * Out: {"card": {"path", "path_none", "pick_hidden", "pick_label",
 * "make_hidden", "allow_hidden", "text", "bad"}: card C as it is now;
 * "viewer": {"words": null when the scans can be listed, else {"text",
 * "bad"}; "allow": Allow access shown}}. */
char* qx_library_view_words(const char* text, size_t length, ft_err* error);

/* One scan folder against its scan.json (library.js scanLook, the part
 * after the folder was listed). In: {"scan": scan.json as read (ok),
 * "files": [[path from the scan folder, its size in bytes, or null when
 * not asked], ...]}: every file there, the sizes of the raws scan.json
 * names that are there. Out: {"proxy": "ok", "missing" or "none",
 * "frames": [{"n", "raw": "ok", "missing", "size changed" or "none",
 * "out": "rendered" or "not rendered"}], "unknown": [the files scan.json
 * does not name, sorted as JS sorts]}. */
char* qx_library_view_look(const char* text, size_t length, ft_err* error);

/* One scan's section in the viewer (viewer.js vwScan, vwFrame, vwState).
 * In: {"look": libScans's scan {id, state, why, scan, frames, proxy,
 * unknown}, "read_only": the library is newer, "writable": the page may
 * write it, "libft": today's libft version}. Out: {"note", "bad": the
 * scan's line and whether it is an error; "tiles": null for a scan that
 * is not ok, else per frame {"n", "label", "state", "text": the state's
 * words, "render": its button's words ("" none), "edit": Edit shown,
 * "thumb": the thumb's path when out/ holds it, else null}; "unknown":
 * the line on files the scan does not name ("" none)}. */
char* qx_library_view_tiles(const char* text, size_t length, ft_err* error);

/* A render's or the editor's frame checked before its files are opened
 * (viewer.js vwRenderNow, editor.js edOpen). In: {"read": scanRead's
 * {state, why, scan}, "n": the frame, "size": the raw's size in bytes
 * (null: not read yet)}. Out: {"why": "" when it can go on, else why
 * not; and when it can: "raw", "bytes": the raw's file and its recorded
 * size, "proxy": the strip's balance, "jpg", "thumb": the render's
 * files from the scan folder, "jpg_name", "thumb_name": their names in
 * out/ and out/thumbs/}. */
char* qx_library_view_frame(const char* text, size_t length, ft_err* error);

/* The editor's panel (editor.js edCtrls, edState). In: {"stock", "look":
 * the scan's, "frame": the frame's record}. Out: {"state": "not
 * rendered", "out of date" or "rendered"; "films": [{"id", "name",
 * "selected"}]: the films of the stock's film type; "own": the first
 * paper choice's words, "own_selected"; "papers": [{"id", "name",
 * "selected"}]: the papers that print the stock}. */
char* qx_library_view_editor(const char* text, size_t length, ft_err* error);

/* The editor's print fitted into its bed (editor.js edDrawNow). In:
 * {"bed_width", "bed_height": the bed in CSS px, "dpr", "compare":
 * Before / after shown, "rotate": the frame's turn, "width", "height":
 * the look's}. Out: {"width", "height": the room in device px, "edge":
 * the print's long side to ask for, 0: no room}. */
char* qx_library_view_fit(const char* text, size_t length, ft_err* error);

/* The editor's canvases for the prints it got (editor.js edDrawNow). In:
 * {"width", "height": qx_library_view_fit's room, "dpr", "prints":
 * [{"w", "h", "orientation"}]}. Out: [{"width", "height": the canvas's
 * pixels, "css_width", "css_height": its size on the page in px}]. */
char* qx_library_view_canvas(const char* text, size_t length, ft_err* error);

/* The editor's choices merged into scan.json as read again (editor.js
 * edWrite). In: {"read": scanRead's {state, why, scan}, "want": {"n",
 * "stock", "look", "cmyd", "rotate", "dust", "detail"}}. Out: {"why": ""
 * or why not, "scan": the record to write (null when not)}. */
char* qx_library_view_merge(const char* text, size_t length, ft_err* error);

/* A new scan's id (library.js scanName). In: {"date": "YYYY-MM-DD",
 * "names": [every entry in scans/]}. Out: "<date>_NNN" as a JSON string,
 * NNN one above the date's highest, 001 for the day's first. */
char* qx_library_view_name(const char* text, size_t length, ft_err* error);

#endif
