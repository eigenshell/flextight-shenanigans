/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's own update as ftwebd_fake serves it: the Pico's update
 * (sc_update.h; notes/specs/2026-11-23-sancho-pico-update-design.md)
 * rehearsed on the host, for the page. A folder stands in for the
 * update domain: update.pub (the public key, 130 hex digits, as
 * tools/release/release.py writes it), <channel>.manifest and the
 * images they name (the url's last part, in the folder). The slot is
 * RAM (1.75 MiB, as on the Pico 2 W), the idle gate the queue
 * (sc_queue_has_job), and the restart only swaps the version GET
 * /api/status reports. ftwebd_fake only (--update-dir): ftwebd itself
 * has no update routes (the Debian box updates with ft-update).
 *
 *   GET  /api/update           viewer; the status (sc_update_write_status):
 *                              {current, current_build, channel,
 *                              available: {version, build, size,
 *                              changelog} | null, state, progress,
 *                              error}; the channel is checked again when
 *                              its last check is UPDATE_CHECK_MS old
 *   POST /api/update/install   202 the status (downloading); 409 a task
 *                              queued, running or waiting, nothing
 *                              available, or not idle; 500 the slot
 *                              refused
 *   POST /api/update/channel   {"channel":"release"|"main"}: 200 the
 *                              status after the channel's check (the
 *                              target version, before any install; the
 *                              same channel: a check again); 409 while
 *                              checking, downloading, verifying or
 *                              ready; 422 a bad body or channel */
#ifndef FTWEBD_UPDATE_H
#define FTWEBD_UPDATE_H

#include <stdbool.h>
#include <stddef.h>

#include "http.h"
#include "sc_events.h"
#include "sc_queue.h"
#include "sc_update.h"

/* Starts the update on folder dir (its update.pub read now), following
 * the release channel, which is checked once. queue is the idle gate;
 * events told of each change (SC_EVENTS_UPDATE). 0, or -1 (said on
 * stderr). */
int update_init(const char* dir, sc_queue* queue, sc_events* events);

/* true once update_init worked: the routes answer; else /api/update is
 * 404, as on ftwebd. */
bool update_is_on(void);

/* The version running now into out (capacity bytes, NUL included;
 * SC_UPDATE_VERSION_MAX always holds it): SC_VERSION (sc_version.h,
 * stamped from git by the Makefile) until an installed
 * update's restart swapped its own in. */
void update_current_version(char* out, size_t capacity);

/* The /api/update routes: n path segments in seg, seg[1] "update". */
void update_route(sc_api_reply* reply, const http_req* r, int n, char** seg,
                  bool is_get, bool is_post);

#endif
