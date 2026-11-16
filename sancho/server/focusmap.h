/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_FOCUSMAP_H
#define FTWEBD_FOCUSMAP_H

/* The focus map's file (focusmap.txt, beside ledger.txt) and its routes
 * (the controller's):
 *
 *   GET  /api/focusmap          the map as text
 *   PUT  /api/focusmap          lines merged, all or none: 200
 *                               {"ok":true,"changed":n}; 400 a bad line;
 *                               507 full
 *   POST /api/focusmap/save     stored now: 200; 500 when that failed
 *   GET  /api/focusmap/status   {"state":"missing|loaded|corrupt",
 *                               "cells","dirty","store_failed"} (state:
 *                               how the map started)
 *
 * Kept in RAM (sc_focusmap); written whole at a job's end (the queue
 * empty again), on POST save and on a clean stop: <file>.tmp, fsync,
 * rename (task_sync_file). */

#include <stdint.h>

#include "http.h"
#include "sc_focusmap.h"

/* Loads path into focusmap (its store writes path). A file that does
 * not read is renamed to <path>.bad (the next store would destroy it),
 * said on stderr, and the map starts empty. 0, or -1 when the file is
 * there but cannot be read (said: ftwebd must not start). */
int32_t focusmap_init(sc_focusmap* focusmap, const char* path);

/* The routes above; n and seg as route() split the path. */
void focusmap_route(sc_focusmap* focusmap, http_conn* s, const http_req* r,
                    int n, char** seg, int get, int put, int post);

#endif
