/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_SETUP_FAKE_H
#define FTWEBD_SETUP_FAKE_H

/* The Wi-Fi setup portal (sancho/setup/sc_setup.h) in ftwebd_fake only, so
 * the page and its API can be tried on the host. On a Sancho the Pico
 * serves it on its own AP (Part A is Pico-only): ftwebd never builds
 * this file. Behind it: a scripted radio and the data partition (plan
 * S2) in a file.
 *
 * The scripted radio: a scan takes about 1 s (half the list while it
 * runs); a join takes about 1.5 s and ends
 *   SSID "Faraway"               failed, reason no_network
 *   a passphrase starting "wrong" failed, reason password
 *   anything else                connected as 192.168.1.77
 * The AP "closes" (a log line) 10 s after /setup/done, at the first
 * request after that. */

#include <stdbool.h>
#include <stdint.h>

#include "http.h"

/* Opens the data partition at flash_path (created erased when missing;
 * NULL: a temporary file, gone at exit) and starts the portal on it.
 * Returns 0, or -1 (the file cannot be opened). */
int32_t setup_fake_init(const char* flash_path);

/* Answers r into reply when its path is one of the portal's (/setup,
 * /setup/scan, /setup/join, /setup/status, /setup/done). Returns true
 * when it did, false when r is someone else's (reply untouched). Any
 * thread may call it. */
bool setup_fake_route(http_req* r, sc_api_reply* reply);

#endif
