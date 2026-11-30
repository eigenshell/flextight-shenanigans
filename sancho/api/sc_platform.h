/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a platform gives Sancho's API (sc_api.h): its clock, unpredictable
 * bytes, its log, the store's named records (focus.txt, dmax.txt) and
 * the page's files. POSIX: sancho/server/platform.c (files in the run
 * folder, the page from --www); the Pico: flash records and the page
 * inside the image (Part D). A record or a page file is answered as a
 * reply the platform fills, so each streams it its own way (a file read
 * a piece at a time, flash read in place). */
#ifndef SC_PLATFORM_H
#define SC_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#include "sc_api_reply.h"

typedef struct sc_platform {
  void* context;
  /* a millisecond clock (it wraps at 2^32: differences stay right) */
  uint32_t (*now_ms)(void* context);
  /* n unpredictable bytes (a session's token): 0, or -1 */
  int32_t (*random)(void* context, uint8_t* bytes, size_t n);
  /* a line for the log (no newline) */
  void (*log)(void* context, const char* line);
  /* name's record written whole: a reader has the old one or the new,
   * and a failed write leaves the old. 0, or -1 */
  int32_t (*store_write)(void* context, const char* name, const char* bytes,
                         size_t n);
  /* name's record as the reply (no-store), 404 when there is none */
  void (*reply_record)(void* context, sc_api_reply* reply, const char* name);
  /* the page's file name as the reply, revalidated by its ETag (304
   * while if_none_match, "" none, still matches), 404 when there is
   * none */
  void (*reply_page)(void* context, sc_api_reply* reply, const char* name,
                     const char* if_none_match);
} sc_platform;

#endif
