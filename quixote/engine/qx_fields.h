/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_fields: the engine's own short texts of numbers (ftw_text after
 * ftw_preview_frame, ftw_dng_begin, ftw_render_begin, ftw_look_begin,
 * ftw_look_print: "key=<n>\n" or "key=<n> <n> ...\n" lines) as JSON, so
 * the page reads them without patterns of its own. ftdev reads the same
 * texts as they are. Browser tier: the heap, no files. */
#ifndef QX_FIELDS_H
#define QX_FIELDS_H

/* text (NUL-terminated) -> a new JSON text (malloc'd: free it; NULL when
 * memory ran out): an object, one member per line "key=value" whose key
 * is letters, digits and _ and whose value is whole numbers (an optional
 * "-", digits), one space between: one number as a number, several as an
 * array, in the lines' order (a key again: its place kept, its last
 * value). Any other line is left out. */
char* qx_fields_json(const char* text);

#endif
