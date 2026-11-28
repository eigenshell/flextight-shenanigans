/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The POSIX platform under Sancho's API (sc_platform.h): the monotonic
 * clock, /dev/urandom, stderr, the scanner's files in the run folder
 * (written to name.tmp and renamed over name: task.h) and the page's
 * files from --www (http.h: a file read a piece at a time, revalidated
 * by ETag). */
#ifndef FTWEBD_PLATFORM_H
#define FTWEBD_PLATFORM_H

#include "sc_platform.h"

/* The platform, the page's files from www (kept: it must outlive it). */
const sc_platform* platform_posix(const char* www);

#endif
