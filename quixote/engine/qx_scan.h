/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_scan: a scan's record, the library's scans/<id>/scan.json (plan
 * 2026-11-26 section 2): read as found (older schemas brought up to this
 * one) and checked, strictly, against this schema. The page keeps the
 * files (library.js); what a record holds and whether it fits is here.
 *
 * Schema 4: every key there, none unknown, each of its type. What does
 * not fit is said by the key's path: "frames[0].raw.bytes is not a whole
 * number from 0", "frames[0].focus is missing", "rating is an unknown
 * key", "frame 1 is there twice". */
#ifndef QX_SCAN_H
#define QX_SCAN_H

#include <stddef.h>

/* the schema this engine reads and writes (scan.json's "schema") */
#define QX_SCAN_SCHEMA 4

/* A scan.json's text as found (length bytes) -> a new JSON text (malloc'd:
 * free it; NULL when memory ran out): {"state","why","scan"}.
 *  - "ok": the record, read as this schema (a v1, v2 or v3 brought up to
 *    v4 in place, only what is missing added), is "scan"; why "".
 *  - "broken": why says what is wrong ("scan.json is not JSON (...)",
 *    "scan.json has no schema (a whole number from 1)", or the check's
 *    reason after "scan.json "); scan null.
 *  - "read-only": a newer schema than QX_SCAN_SCHEMA; why says which;
 *    scan null. */
char* qx_scan_state(const char* text, size_t length);

/* A record's JSON text (length bytes) against schema 4 -> a new text
 * (malloc'd: free it; NULL when memory ran out): "" when it fits, else
 * what does not ("ppi is not a number"). Text that is not JSON: "it is
 * not JSON (...)". */
char* qx_scan_check(const char* text, size_t length);

#endif
