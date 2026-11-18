/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_TARGET_H
#define FTWEBD_TARGET_H

/* The WebDAV connections' file (connections.txt, beside ledger.txt;
 * 0600) and their routes (the controller's; bodies key=value lines):
 *
 *   GET  /api/connections              text, one record each:
 *                                        conn=<id>\nname=...\nurl=...\n
 *                                        user=...\npassword=set|unset\n
 *                                        resume=...\n\n
 *                                      (an empty body: no connections)
 *   PUT  /api/connections/{id}         name=, url=, user=, [password=]
 *                                      ?create=1 creates (409 "id:
 *                                      exists"), no flag edits (404 no
 *                                      such); 201 created, 200 edited:
 *                                      the list as GET; 422 bad, 409
 *                                      busy, 500 not stored
 *   POST /api/connections/{id}/test    the probe: 200 {"ok",
 *                                      "resume"|"error"}, 404, 409 busy
 *   DELETE /api/connections/{id}       200 {"ok":true}, 404, 409 busy
 *   POST /api/connections/{id}/upload?name=<file>&offset=<n>
 *        [&size=<total>][&exact=1]   one segment of a quick-scan file
 *        [&again=1][&upload=<url>]   (size= on the last segment only:
 *                                    the file's end; again: a retry
 *                                    after a lost answer; resume=tus:
 *                                    size= on the first, upload= the
 *                                    URL its answer gave on the later
 *                                    ones, the connection's scheme,
 *                                    host and port only, else 422)
 *                                      (decision 16), at most
 *                                      HTTP_BODY_MAX, streamed into
 *                                      sc_webdav and not kept: 200
 *                                      {"name","offset"[,"upload"]}
 *                                      (the final name, the bytes there
 *                                      now; tus: the upload URL, also
 *                                      on a 502 once it is known), 404,
 *                                      409 exact name taken, a later
 *                                      offset's file missing or of
 *                                      another size, or {"error":"busy"}
 *                                      (the archive holds the
 *                                      connection: retry), 413 too
 *                                      large for resume=none, 422 bad,
 *                                      502 {"error","fatal"} the target
 *                                      failed (fatal: 401, 403, 507)
 *
 * target.txt is read once, when connections.txt is absent, into one
 * connection {id:"default", name:"default"} and stored; an empty
 * connections.txt blocks a re-import. /api/target is the deprecated
 * alias for id "default":
 *
 *   GET  /api/target         url=, user=, password=set|unset, resume=
 *                            (the password itself never leaves)
 *   PUT  /api/target         url=, user=[, password=] merged; a URL is
 *                            required: 200 the GET view, 422 bad, 409
 *                            busy, 500 not stored
 *   POST /api/target/test    the probe: 200 {"ok", "resume"|"error"},
 *                            409 busy, 422 no target saved
 *
 * Kept in RAM; written whole on each change (task_sync_file_mode). */

#include <stdbool.h>
#include <stdint.h>

#include "http.h"
#include "sc_net.h"
#include "sc_target.h"
#include "sc_webdav.h"

/* Loads connections.txt (missing: read legacy_path once and store it;
 * both missing: nothing saved, no file written). is_busy: a job is in
 * progress (PUT, the test and DELETE refuse then); ca_file: the probe's
 * TLS roots. 0, or -1 when a file is there but does not read (said:
 * ftwebd must not start). */
int32_t target_init(const char* path, const char* legacy_path,
                    bool (*is_busy)(void), const char* ca_file);

/* a copy under the lock */
void target_list(sc_connections* copy);

/* a copy of the connection's target: 0, or -1 when there is no such
 * connection */
int32_t target_connection_get(const char* id, sc_target* copy);

/* the probe's finding, stored onto connection id (a copy from
 * target_connection_get); 0, -1 when connections.txt was not written
 * (nothing changed), or -2 when the connection's url or user is no
 * longer probed's (a Save during the Test: nothing stored) */
int32_t target_set_resume(const char* id, const sc_target* probed,
                          sc_resume_dialect resume);

/* One request of the upload route, its query parsed. name is the file
 * below the connection's url ([^/], not starting with '.'); offset 0
 * picks the free name (_2, ...; exact: that name or 409) and its PUT
 * carries If-None-Match: *; a later offset names the file the first
 * request answered. size 0: the total not known yet (a JPEG encoded
 * while the scan runs, decision 17), so not the last segment; the last
 * one carries the size. resume=none: one request is the whole file,
 * with its size. resume=tus: the size on the first (the creation's
 * Upload-Length), the upload URL on the later ones. */
typedef struct target_segment {
  const char* id;
  const char* name;
  bool is_exact;
  uint64_t size, offset;
  const char* bytes;
  size_t length;
  /* again=1: a retry after the page lost this request's answer (a file
   * already holding exactly these bytes there is taken as written) */
  bool is_again;
  /* resume=tus: the upload URL of a later segment (NULL or "": the
   * first) */
  const char* upload;
} target_segment;

/* name, with its _n when it got one */
#define TARGET_NAME_MAX 192

typedef struct target_upload_answer {
  /* the HTTP status the route answers with */
  int status;
  /* 502 only: every retry fails the same way (401, 403, 507) */
  bool is_fatal;
  /* 200: the bytes of the file there now */
  uint64_t offset;
  /* 200: the final name */
  char name[TARGET_NAME_MAX];
  /* not 200: why (never a credential) */
  char reason[SC_REASON_MAX];
  /* resume=tus: the upload URL ("" none) */
  char upload[SC_UPLOAD_URL_MAX];
} target_upload_answer;

/* the upload route's work over net (the route: net_posix_ops; tests: a
 * fake server); nothing of the segment stays after it */
void target_upload(const target_segment* segment, const sc_net_ops* net,
                   target_upload_answer* answer);

/* the route's: target_upload over the one connection (net.h) taken for
 * the whole request, or 409 "busy" at once when another holds it */
void target_upload_relay(const target_segment* segment,
                         target_upload_answer* answer);

/* The routes above; n and seg as route() split the path; seg[1] is
 * "target" (the alias) or "connections". */
void target_route(http_conn* s, const http_req* r, int n, char** seg, int get,
                  int put, int post, int del);

#endif
