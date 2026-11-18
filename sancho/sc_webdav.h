/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_WEBDAV_H
#define SC_WEBDAV_H

/* The WebDAV upload stream (output spec 6) over the transport seam
 * (sc_net.h): the url parse, Basic auth, HTTP/1.1 requests and
 * responses, the upload in segments with retries and resume, and the
 * probe behind POST /api/target/test. No heap: an sc_upload holds all
 * it needs (SC_UPLOAD_BYTES), so a caller can keep one statically. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_net.h"
#include "sc_target.h"

typedef enum {
  SC_UPLOAD_OK = 0,
  /* this file failed; reason says why */
  SC_UPLOAD_FAILED = -1,
  /* every later upload to this target fails the same way (401, 403,
   * 507) */
  SC_UPLOAD_FATAL = -2
} sc_upload_result;

/* fills buffer with bytes [offset, offset + length) of the segment */
typedef void sc_upload_source(void* context, uint64_t offset, uint8_t* buffer,
                              size_t length);

/* "reconnecting to target (12s)" and the like; NULL: silent */
typedef void sc_upload_report(void* context, const char* line);

typedef struct sc_upload_config {
  const sc_target* target;
  const sc_net_ops* net;
  /* set: give up at once ("aborted") */
  volatile int* abort;
  /* 60000 (output spec 6); 0: no retry here, the caller retries
   * (the quick-scan relay, decision 16) and reason is the failure's */
  uint32_t give_up_ms;
  /* 10000: a stall counts as a failure */
  uint32_t io_timeout_ms;
  sc_upload_report* report;
  void* report_context;
  /* the path asked for only: a taken name fails rather than get _2
   * (a .jpg.txt beside its .jpg) */
  bool is_exact;
  /* The segment's bytes, to find them there already (a GET compares;
   * NULL: never). begin, on the relay's retry after a lost answer
   * (again=1): a taken name holding exactly these landed_length bytes
   * is that lost write's, taken as written. resume: the bytes past
   * offset there must be a prefix of these. */
  sc_upload_source* landed_source;
  void* landed_context;
  uint64_t landed_length;
} sc_upload_config;

/* a parsed target url */
typedef struct sc_url {
  bool is_tls;
  /* a name or an IPv4 address (no IPv6 literal) */
  char host[128];
  uint16_t port;
  /* the path below the host, no trailing '/' ("" for the root) */
  char base[SC_TARGET_URL_MAX];
} sc_url;

/* "http(s)://host[:port][/path]". 0, or -1 with reason. */
int32_t sc_parse_url(const char* text, sc_url* url, char reason[SC_REASON_MAX]);

/* "Basic " and base64 of user:password into out (NUL-ended, cut at
 * capacity) */
void sc_basic_authorization(const char* user, const char* password, char* out,
                            size_t capacity);

/* one response's head */
typedef struct sc_http_response {
  int32_t status;
  /* Content-Length, -1: none (chunked or to the close) */
  int64_t content_length;
  bool is_chunked, is_close;
  /* TUS: Upload-Offset and Upload-Length, -1: none */
  int64_t upload_offset, upload_length;
  /* TUS: Tus-Resumable came; Tus-Extension lists creation */
  bool is_tus, has_creation;
} sc_http_response;

/* a TUS upload URL at its longest, NUL included (OpenCloud's carry a
 * token) */
#define SC_UPLOAD_URL_MAX 1024

/* the highest number a taken name gets (03_2.dng .. 03_99.dng) */
#define SC_UPLOAD_SUFFIX_MAX 99

/* path with number n (output spec: _2, _3, ...): 1 path as it is; else
 * _n before the last component's extension ("s1/03.dng" with 2:
 * "s1/03_2.dng"), or at its end when it has none. Into out; 0, or -1
 * when it does not fit. The local writer's rule too. */
int32_t sc_suffixed_name(const char* path, uint32_t n, char* out,
                         size_t capacity);

typedef struct sc_upload sc_upload;
struct sc_upload {
  sc_upload_config config;
  sc_url url;
  /* the file's name below the url: the path asked for, or with _2, _3,
   * ... before its extension when that name was taken (output spec:
   * never overwrite) */
  char path[SC_TARGET_URL_MAX + 128];
  /* the path asked for */
  char wanted[SC_TARGET_URL_MAX + 128];
  /* path's number: 1 the wanted name, n its _n */
  uint32_t suffix;
  /* wiped at the upload's end, its cancel and a failed begin */
  char authorization[256];
  uint64_t total, acknowledged;
  /* resume=none: one PUT streams the whole file */
  bool is_single, is_connected, is_request_open, has_begun;
  /* the first segment's PUT went out once: a partial file of path may
   * be ours, so its retries carry no If-None-Match */
  bool is_first_tried;
  /* begin or resume found the segment there already (landed_source):
   * no PUT, the bytes are acknowledged */
  bool is_landed;
  /* the name's file is not this upload's (resume: missing, or another
   * size than the offset): the relay's 409 */
  bool is_conflict;
  /* the current segment's failures so far (0: none), the first one's
   * time */
  uint32_t failures, failing_since_ms;
  /* resume=tus (decision 18): the segments PATCH location, the upload
   * URL (absolute, the connection's origin); is_creating: the next
   * answer's Location goes into location */
  bool is_tus, is_creating;
  /* tus resume: the segment's first skip bytes there already */
  uint64_t skip;
  char location[SC_UPLOAD_URL_MAX];
  uint8_t buffer[4096];
};
#define SC_UPLOAD_BYTES sizeof(sc_upload)

/* Reads one response from upload's open connection (config.net, each
 * receive bounded by config.io_timeout_ms) into *response, skipping any
 * 1xx. Its body (Content-Length, chunked, or to the close) is drained;
 * when body is not NULL, up to capacity - 1 bytes of it are kept there,
 * NUL-ended. is_head: the answer to a HEAD (no body whatever the head
 * says). 0, or -1 (an I/O error, a timeout or a bad head). */
int32_t sc_http_read_response(sc_upload* upload, bool is_head,
                              sc_http_response* response, char* body,
                              size_t capacity);

/* path below the target's url, e.g. "roll-12_s1/03.dng"; MKCOL each
 * folder. An existing file is never overwritten: the first free name
 * of path, path_2, path_3, ... (before the extension: 03_2.dng; HEAD
 * each) goes into upload->path, and the first PUT carries
 * If-None-Match: * (a file that appears meanwhile: the next name, or
 * with resume=none a failed upload that leaves it alone). Connect,
 * HEAD and MKCOL are retried as segments are (the backoff, give_up_ms);
 * a connect refused for good (sc_net_ops' -2: TLS, the LAN rule) is
 * FATAL. With landed_source a taken name holding exactly the segment
 * is the lost write's: its name, is_landed. */
sc_upload_result sc_upload_begin(sc_upload* upload,
                                 const sc_upload_config* config,
                                 const char* path, uint64_t total_bytes,
                                 char reason[SC_REASON_MAX]);

/* the next length bytes of the file; source may be called again for
 * the same bytes on a retry (they must not change). tus: a PATCH at
 * the upload's offset (Upload-Offset), past the skip of a resume */
sc_upload_result sc_upload_segment(sc_upload* upload, uint64_t length,
                                   sc_upload_source* source, void* context,
                                   char reason[SC_REASON_MAX]);

sc_upload_result sc_upload_end(sc_upload* upload, char reason[SC_REASON_MAX]);

/* A later request of a file sent in several (the quick-scan relay,
 * decision 16): path is the name the first segment got, offset the
 * bytes already there; no MKCOL, no If-None-Match, the next segment a
 * Content-Range PUT at offset. resume=content-range only. A file is
 * never overwritten, so path is HEADed first: it must hold offset
 * bytes (Content-Length), or up to offset + landed_length whose bytes
 * past offset are this segment's first (an earlier try of it, cut or
 * with its answer lost; all of it: is_landed, no PUT). Else FAILED
 * with is_conflict (missing, another size or bytes, no size). OK,
 * FAILED or FATAL (401, 403, 507) with reason. */
sc_upload_result sc_upload_resume(sc_upload* upload,
                                  const sc_upload_config* config,
                                  const char* path, uint64_t total_bytes,
                                  uint64_t offset, char reason[SC_REASON_MAX]);

/* Is url on the connection url's origin (scheme, host in any case,
 * port; any path)? The TUS upload URL is accepted only so: the
 * credentials never go to another origin. */
bool sc_webdav_same_origin(const char* connection_url, const char* url);

/* resume=tus (decision 18), the first request of a file: the free name
 * of path as sc_upload_begin finds it (HEAD path, path_2, ...; no
 * MKCOL: path is a name at the url's root), then the creation: POST to
 * the url's collection with Tus-Resumable 1.0.0, Upload-Length
 * total_bytes (no defer-length) and Upload-Metadata filename (the
 * name, base64); a 409 or 412 there takes the next name. The answer's
 * Location (resolved against the request's URL) must be on the
 * connection's origin; it goes into upload->location. HEAD and POST
 * are retried as sc_upload_begin's (give_up_ms; the relay's 0: none).
 * OK, FAILED or FATAL with reason. */
sc_upload_result sc_upload_tus_begin(sc_upload* upload,
                                     const sc_upload_config* config,
                                     const char* path, uint64_t total_bytes,
                                     char reason[SC_REASON_MAX]);

/* resume=tus, a later request: upload_url the upload URL the first
 * request answered (another origin: FAILED, no request sent), offset
 * the page's bytes there (0 too: the first PATCH lost). HEAD it for
 * Upload-Offset: offset goes on; past offset within landed_length the
 * segment's first bytes are there (skip; all of it: is_landed); else
 * FAILED with is_conflict. total_bytes 0: the HEAD's Upload-Length.
 * No retry here (the relay's page retries). */
sc_upload_result sc_upload_tus_resume(sc_upload* upload,
                                      const sc_upload_config* config,
                                      const char* upload_url,
                                      uint64_t total_bytes, uint64_t offset,
                                      char reason[SC_REASON_MAX]);

/* the end of one request of a file sent in several: the connection
 * closed, the credentials wiped, the partial file left for the next
 * request */
void sc_upload_release(sc_upload* upload);

/* after a failure: best-effort DELETE of the partial file, connection
 * closed */
void sc_upload_cancel(sc_upload* upload);

/* POST /api/target/test's work: HEAD (an existing .sancho-probe is
 * left alone: FAILED), auth, PUT (If-None-Match: *), a Content-Range
 * PUT, GET, DELETE; content-range when the partial PUT took, else an
 * OPTIONS with Tus-Resumable: tus when its Tus-Extension lists
 * creation, else none */
sc_upload_result sc_webdav_probe(const sc_target* target, const sc_net_ops* net,
                                 sc_resume_dialect* resume,
                                 char reason[SC_REASON_MAX]);

#endif
