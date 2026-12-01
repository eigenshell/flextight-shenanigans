/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_texts: the words the page says or writes from the engine's results:
 * a DNG's description and date, the focus map's and the edge check's
 * warnings, the re-detect's note, the holder code an END record names
 * and the landing page's resolution buttons.
 *
 * Written as the page wrote them: a number as JS's String() and
 * toFixed() write it, a value of any kind as "..." + value joins it. The
 * results come in as the engine wrote them (JSON) or as the page's
 * JSON.stringify gave them back; both read the same. */
#ifndef QX_TEXTS_H
#define QX_TEXTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* the page's clock: year, month (1-12), day, hours, minutes, seconds */
#define QX_TEXTS_CLOCK_FIELDS 6

/* A DNG's ImageDescription (plan decision U4) and DateTime, a frame's
 * and the strip proxy's alike. words: a JSON object (length bytes); of
 * its holder, ppi, bin, scan, emulsion, frame and proxy, those given, in
 * that order, as "key=value" with one space between. clock: count values,
 * QX_TEXTS_CLOCK_FIELDS of them, the page's local time. -> *text (malloc'd:
 * free it): {"description", "date": "YYYY:MM:DD hh:mm:ss"}. -1 with error
 * when words is no object, the clock is not whole, or memory ran out. */
int32_t qx_texts_dng(const char* words, size_t length, const int32_t* clock,
                     size_t count, char** text, ft_err* error);

/* The clock's day as the focus map dates a result: YYYYMMDD. -1 with
 * error when the clock is not whole or the day is past what fits. */
int32_t qx_texts_day(const int32_t* clock, size_t count, ft_err* error);

/* The edge check's blocks out of their band, as said: what (the task's
 * name, "frame 3"), result: the engine's edge result ({blocks, low, high},
 * length bytes). -> *text (malloc'd: free it): {"said": [one warning per
 * block out], "marks": [the at of each that has one, the strip's marks]}.
 * -1 with error when the result is not such an object or memory ran out. */
int32_t qx_texts_edge(const char* what, const char* result, size_t length,
                      char** text, ft_err* error);

/* "focus calibration required at <bucket>" with its reason (spec 10):
 * is_edge, a sweep found no peak inside its reach (rule a); else the
 * map's median past DOF95, when result's warn says so (rule b). result:
 * the engine's {bucket, median, dof95, warn} (length bytes). -> *text
 * (malloc'd: free it), "" when there is nothing to say. -1 with error as
 * qx_texts_edge. */
int32_t qx_texts_calibration(const char* result, size_t length, bool is_edge,
                             char** text, ft_err* error);

/* What a re-detect did with the user's frames: result: the engine's {n,
 * shift} (length bytes). -> *text (malloc'd: free it), "" when there were
 * none. -1 with error as qx_texts_edge. */
int32_t qx_texts_redetect(const char* result, size_t length, char** text,
                          ft_err* error);

/* The focus map's warning as the page boots it: load_error, why
 * Sancho's map could not be read (NULL: it was); unknown: the engine's
 * list of its keys that are no holder type (JSON, unknown_length bytes);
 * status: Sancho's /api/focusmap/status (JSON, null when it did not
 * answer). The last that applies wins. -> *text (malloc'd: free it), ""
 * when all is well. -1 with error as qx_texts_edge. */
int32_t qx_texts_focusmap_warning(const char* load_error, const char* unknown,
                                  size_t unknown_length, const char* status,
                                  size_t status_length, char** text,
                                  ft_err* error);

/* The holder code an END record's text names (length bytes), as the page
 * found it: "holder_code=" not after a letter, digit or _, then the
 * characters up to white space (at least one). Its place in *start and
 * *code_length; false when the text names none. */
bool qx_texts_find_holder_code(const char* end, size_t length, size_t* start,
                               size_t* code_length);

/* The landing page's resolution buttons: resolutions, the engine's list
 * of {ppi, mp, px, dmax, dmax_scale, dmax_taken} (length bytes); why
 * (NUL-terminated, "" none): why this scanner's Dmax could not be measured.
 * -> *text (malloc'd: free it): the same list, each with its "html" (the
 * button's) and "title". -1 with error as qx_texts_edge. */
int32_t qx_texts_resolutions(const char* resolutions, size_t length,
                             const char* why, char** text, ft_err* error);

#endif
