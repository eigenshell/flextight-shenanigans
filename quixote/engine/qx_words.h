/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_words: what the page says about Sancho's own update (update.js) and
 * about the scanner's microcode (microcode.js), from Sancho's answers.
 * Each function reads an answer as the page's JS read it (JS's String()
 * of a value, its truthiness, its ToNumber of null, booleans and numbers)
 * and gives a new JSON text (malloc'd: free it; NULL when memory ran
 * out). Browser tier: the heap and formatting into buffers, no files.
 *
 * Text that is not JSON reads as an answer with nothing in it. A number
 * Sancho sends as a string reads as NaN (JS would read its digits):
 * Sancho sends numbers. */
#ifndef QX_WORDS_H
#define QX_WORDS_H

#include <stddef.h>
#include <stdint.h>

#include "ft_microcode.h"

/* Sancho's update status (GET /api/update's answer, or a POST's: its
 * JSON text, length bytes: {current, current_build, channel, available:
 * {version, build, size, changelog} | null, state, progress, error}) and
 * the version Sancho runs when it is another than the page was loaded
 * with (NUL-terminated; "" none) -> {
 *   "notice": the header's line ("" none),
 *   "running": "<current> (build <n>)",
 *   "channel": the channel the select shows,
 *   "state": the state in words, with its progress,
 *   "size": "build <n>, <size in KB or MB>" ("" nothing offered),
 *   "changelog": [its lines, the empty ones left out],
 *   "moving": a download or its check under way (the bar shows),
 *   "max", "value": the bar's (the offer's size, the progress),
 *   "install": the Install button's text,
 *   "can_install": the state idle and an offer,
 *   "settled": idle or failed (Check now and the channel can be used),
 *   "active": an install under way (Sancho asked often),
 *   "why": {"away", "idle", "busy"}: why Install cannot be used now,
 *     beyond what the state says ("" nothing), when another device
 *     controls the scanner (away), when this page does and no task is
 *     queued, running or waiting (idle), or one is (busy)}. */
char* qx_words_update_view(const char* status, size_t length,
                           const char* running);

/* Sancho's microcode status (GET /setup/microcode's answer: its JSON
 * text, length bytes: {scanner: loader|microcode|none, stored: null |
 * {sha256, version, models}, state: idle|uploading|failed, error}) -> {
 *   "needed": the step shows: an upload runs, or the loader waits and
 *     Sancho has nothing that worked to give it,
 *   "outcome": an upload being waited for: "wait" (it runs), "runs" (the
 *     microcode answers) or "failed",
 *   "failed_retry", "failed_pick": the words for "failed", after a send
 *     (Try again) and in the step (pick the file again),
 *   "step": null | {"text", "is_error"}: the step's first words,
 *   "version": the settings row's ("none stored"),
 *   "replace": the settings button's text}. */
char* qx_words_microcode_status(const char* status, size_t length);

/* Sancho's answer to the microcode's POST: its HTTP status and its JSON
 * text (length bytes; "{}" when it had none) -> {
 *   "accepted": status 202,
 *   "refusal": why it was refused, in words ("" accepted),
 *   "uploading": an upload to the scanner started,
 *   "stored": the words for a file stored only,
 *   "runs": the words for an upload whose microcode answers}. */
char* qx_words_microcode_sent(int32_t http_status, const char* answer,
                              size_t length);

/* A picked file's check (match, length bytes) and its name
 * (NUL-terminated) -> {"result": "ok"|"size"|"unknown", "refusal": why
 * it is not sent, in words ("" ok)}. */
char* qx_words_microcode_picked(const ft_microcode_match* match, size_t length,
                                const char* name);

#endif
