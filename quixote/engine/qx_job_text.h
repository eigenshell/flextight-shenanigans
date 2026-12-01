/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_job_text: a strip's job text (strip.preview.job, strip.job: the
 * engine's own ftw_job_text) as the review reads it line by line for its
 * undo and its re-detect: what the user's edits built, which frames two
 * versions differ in, and the text with the page's focus peeks.
 *
 * Read as the page read it: lines split at \n, "[frame N]" a frame's
 * section (N decimal), "key = value" lines, a value up to a '#'. */
#ifndef QX_JOB_TEXT_H
#define QX_JOB_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Whether a job text (length bytes) is one the user's edits built: a
 * frame of type user, or a number retired (next_frame above every
 * frame's number plus one). */
bool qx_job_text_is_structural(const char* text, size_t length);

/* The frames whose type or window differ between two job texts, or that
 * are in only one of them -> a new JSON text (malloc'd: free it; NULL when memory ran out), a
 * list of their numbers: the old text's frames first, then the new
 * one's, each in ascending order.
 *
 * include is not compared, on purpose: it is the plan's (a skipped or
 * unplanned frame says no), worked out again after an undo. Compared, a
 * frame skipped or confirmed since the edit would count as changed by
 * the undo: refused, or set to rescan, though the undo never touches it. */
char* qx_job_text_changed(const char* was, size_t was_length, const char* now,
                          size_t now_length);

/* A job text with each frame's peek as the page has it now: every "peek ="
 * line dropped, then "peek = yes" after each frame's section line whose
 * frame peeks. peeks: count pairs of (frame number, 0 or 1), the frames
 * the page holds a peek for; every other frame peeks when default_peek
 * is 1. -> a new text (malloc'd: free it; NULL when memory ran out). */
char* qx_job_text_with_peeks(const char* text, size_t length,
                             const int32_t* peeks, size_t count,
                             int32_t default_peek);

#endif
