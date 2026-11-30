/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_library: the library folder's marker, <library>/library.json (spec
 * 2026-11-24 library folder): {"format": "flextight-library", "schema":
 * 1}, its two keys and no more. What the page's library.js finds in a
 * folder's library.json, and the one it writes into a new library. */
#ifndef QX_LIBRARY_H
#define QX_LIBRARY_H

#include <stddef.h>

/* library.json's "format" */
#define QX_LIBRARY_FORMAT "flextight-library"
/* the schema this engine reads and writes; a newer one: read only */
#define QX_LIBRARY_SCHEMA 1

/* A library.json's text as found (length bytes) -> a new JSON text
 * (malloc'd: free it; NULL when memory ran out): {"state","why","schema"}:
 *  - "library": this format, schema QX_LIBRARY_SCHEMA or older, its two
 *    keys and no more; why "".
 *  - "newer": a newer schema (read only); why says which.
 *  - "broken": why says what is wrong ("library.json is not JSON (...)",
 *    "library.json has an unknown key \"x\"", ...); schema 0. */
char* qx_library_state(const char* text, size_t length);

/* A new library's library.json -> a new text (malloc'd: free it; NULL
 * when memory ran out), as the page wrote it: JSON, two spaces deep, a
 * newline at its end. */
char* qx_library_new_text(void);

#endif
