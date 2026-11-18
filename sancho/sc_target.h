/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_TARGET_H
#define SC_TARGET_H

/* The WebDAV target (output spec 5): its url, user, password and the
 * resume dialect the last Test found. Parses and formats target.txt,
 * key=value lines, '\n'-ended:
 *
 *   url=https://nas.lan/dav/scans
 *   user=scan
 *   password=secret
 *   resume=untested
 *
 * The password is write-only: the GET view says only set or unset. No
 * heap, no files: where target.txt lives is the caller's
 * (sancho/server/target.c). A reason never holds a value, so it can be
 * logged. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_queue.h"

/* the field sizes, NUL included */
#define SC_TARGET_URL_MAX 256
#define SC_TARGET_USER_MAX 128
#define SC_TARGET_PASSWORD_MAX 128

/* how a broken upload resumes (the probe's finding) */
typedef enum {
  SC_RESUME_UNTESTED,
  /* one PUT of the whole file; a drop fails the task */
  SC_RESUME_NONE,
  /* PUT with Content-Range (Apache mod_dav) */
  SC_RESUME_CONTENT_RANGE,
  /* TUS 1.0.0 creation + PATCH (oCIS, OpenCloud: decision 18); the
   * quick-scan relay's only; an archive there is one PUT */
  SC_RESUME_TUS
} sc_resume_dialect;

typedef struct sc_target {
  /* "" when nothing is saved */
  char url[SC_TARGET_URL_MAX];
  char user[SC_TARGET_USER_MAX];
  char password[SC_TARGET_PASSWORD_MAX];
  sc_resume_dialect resume;
} sc_target;

/* Parses target.txt (url, user, password, resume; a missing key stays
 * empty or untested; unknown keys refused; a resume word no longer
 * known, such as x-update-range, loads as untested). Empty text:
 * nothing saved.
 * 0, or -1 with reason. */
int32_t sc_target_parse(const char* text, size_t length, sc_target* target,
                        char reason[SC_REASON_MAX]);

/* Formats target into text. with_password true: the file; false: GET's
 * view (password=set|unset). The length written, or 0 when capacity is
 * too small. */
size_t sc_target_format(const sc_target* target, bool with_password, char* text,
                        size_t capacity);

/* Merges a PUT body (url, user, password lines) over current into
 * merged: a missing line keeps the field, "password=" clears it, and a
 * changed url or user resets resume to untested. resume is not set by
 * a PUT (the Test finds it). 0, or -1 with reason. */
int32_t sc_target_merge(const sc_target* current, const char* body,
                        size_t length, sc_target* merged,
                        char reason[SC_REASON_MAX]);

/* untested | none | content-range */
const char* sc_target_resume_word(sc_resume_dialect resume);

/* Named WebDAV connections (output spec 11): the list Setup edits and an
 * archive task names. No heap, no files. */
#define SC_CONNECTION_NAME_MAX 64
#define SC_CONNECTIONS_MAX 8
typedef struct sc_connection {
  char id[SC_CONNECTION_ID_MAX];
  /* display text; may repeat */
  char name[SC_CONNECTION_NAME_MAX];
  sc_target target;
} sc_connection;
typedef struct sc_connections {
  sc_connection items[SC_CONNECTIONS_MAX];
  uint32_t count;
} sc_connections;
bool sc_connection_id_ok(const char* id);
/* connections.txt: "conn=<id>" then name=, url=, user=, password=,
 * resume=; a blank line between records (skipped); id, name and a
 * parseable url required; duplicate ids, unknown keys and a record past
 * SC_CONNECTIONS_MAX refused. 0 or -1 with reason. */
int32_t sc_connections_parse(const char* text, size_t length,
                             sc_connections* list, char reason[SC_REASON_MAX]);
/* the file (with_password) or GET's view (password=set|unset); 0 bytes
 * for an empty list; 0 also when capacity is too small. */
size_t sc_connections_format(const sc_connections* list, bool with_password,
                             char* text, size_t capacity);
const sc_connection* sc_connections_find(const sc_connections* list,
                                         const char* id);
/* a PUT body over id: create when absent (name and url required), else
 * merge (missing lines kept, "password=" clears, a changed url or user
 * resets resume). conn is not a body key. 0 or -1 with reason. */
int32_t sc_connections_put(sc_connections* list, const char* id,
                           const char* body, size_t length,
                           char reason[SC_REASON_MAX]);
int32_t sc_connections_remove(sc_connections* list, const char* id); /* -1 */

#endif
