/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftwebd: Sancho's web server. Owns the scanner (libsancho in-process:
 * the task queue, its ledger and the session lock), serves the page,
 * the strip folders and their files, takes the page's tasks as JSON and
 * streams what happens (SSE) and each scan's data (the data ring:
 * sc_data.h; Sancho keeps no scan file). LAN only; one controlling page at a
 * time (the session token is a lock, not security). The server does no image or
 * planning work: the page does (ftweb.wasm); here files are only checked before
 * they are kept.
 *
 *   ftwebd [--port 8080] [--strips strips] [--www www] [--archive dir]
 *          [--microcode file] [--session-alive-ms 30000]
 *          [--ca-file /etc/ssl/certs/ca-certificates.crt]
 *          [--target-give-up-ms 60000] [--tls-dir .] [--no-tls]
 *
 * --microcode: the MICROCOD.3XX uploaded when the scanner answers as its
 * loader (after a power-up); without it ftwebd looks beside itself,
 * then in the current directory. --session-alive-ms: how long a
 * controller with no event stream and no request stays alive (tests
 * shorten it). --ca-file: the PEM roots an https target's certificate
 * must chain to (its name is checked too; nothing goes unverified).
 * --target-give-up-ms: how long an upload segment keeps retrying a
 * target before the file fails (output spec 6; tests shorten it). Run
 * it from its folder: focus.txt (the lens model, read
 * once at start), dmax.txt (the page's measured Dmax), ledger.txt, focusmap.txt and connections.txt are there
 * (target.txt, the old one-target file, is imported once as "default").
 * https on --port (tls.h: the key and self-signed certificate made in
 * --tls-dir; plain http there is answered with a 301 to https);
 * --no-tls: plain http only, as before. ftwebd_fake is plain unless
 * given --tls (the tests speak http).
 *
 * A request carries the controller's token as the header X-Sancho-Token
 * or the query's token= (an EventSource cannot send headers). Without
 * one (a viewer) only the routes marked "viewer" answer: no token 401,
 * another token 403.
 *
 *   GET  /, /index.html, /<file>        viewer; the page's files (ETag)
 *   GET  /api/status                    viewer; {"version"}
 *   GET  /api/scans                     viewer; recent scans: [] (to come)
 *   POST /api/session[?force=1|?attach=1]  viewer; claim: 200 {token,
 *                                       epoch}, 409 held | busy (force:
 *                                       the job ends, then granted;
 *                                       attach: control of a detached
 *                                       job, which runs on detached)
 *   POST /api/session/detach            the job runs on without the page
 *                                       (409: no job, a task needs the
 *                                       page)
 *   DELETE /api/session                 release (409 busy during a job
 *                                       that is not detached)
 *   GET  /api/tasks                     viewer; the snapshot {rev,
 *                                       is_park_failed, is_ledger_failed,
 *                                       detached,
 *                                       tasks:[{id, strip, kind, name,
 *                                       frames, state, reason, crops}]}
 *   POST /api/tasks                     a task (JSON): 202 {id}; 422 bad
 *                                       or unsafe, 404 no such strip,
 *                                       409 name exists, 507 full
 *   PUT  /api/tasks/{id}/focus          a waiting task's answer:
 *                                       {"offset":N} | {"sweep":[..]}
 *   DELETE /api/tasks/{id}              drop a queued task; stop a running
 *                                       or waiting one
 *   GET  /api/tasks/{id}/data?from=N    the task's records from index N on
 *                                       (sc_data.h's wire), as they come;
 *                                       records below N are freed. Ends
 *                                       once the task ended and all went
 *                                       out; a newer GET ends it at once.
 *                                       404 no such task, 409 an archive
 *                                       task (no stream), 410 its records
 *                                       are gone
 *   POST /api/tasks/{id}/ack?record=N   frees the records below N: 200,
 *                                       410 the ring is not the task's
 *   DELETE /api/tasks?state=queued      {"dropped":n}
 *   GET  /api/tasks/events?since=rev    viewer; SSE: events queue, session
 *                                       and line, id = rev (since= or
 *                                       Last-Event-ID; none: the latest
 *                                       queue and session first)
 *   GET|PUT /api/focus.txt              the lens model (PUT: checked,
 *                                       used from the next start)
 *   GET|PUT /api/dmax.txt               the Dmax the page measured from
 *                                       the calibration lines
 *                                       (ft_dmax_text.h; PUT: checked)
 *   GET  /api/ledger                    viewer; ledger.txt
 *   PUT  /api/ledger/{id}               {"stats":"..."} on task id's line
 *   GET|PUT /api/focusmap               the focus map (focusmap.h): text;
 *                                       PUT merges lines (400 bad, 507 full)
 *   POST /api/focusmap/save             to flash now (also at a job's end)
 *   GET  /api/focusmap/status           {state, cells, dirty, store_failed}
 *   GET  /api/strips                    viewer; [{name, job, png, print}]
 *   POST /api/strips  name=[&type=quick|archive&ppi=&holder=&emulsion=
 *                     [&film=&hid=]]
 *   GET|PUT /api/strips/{s}/strip.job, strip.print, strip.preview.job,
 *           strip.review, strip.focus, strip.undo   whole file (PUT:
 *                                       checked; strip.undo: its job texts
 *                                       must parse)
 *   GET  /api/strips/{s}/strip.scan     the landing page's choices
 *   GET|DELETE /api/strips/{s}/strip.resume   an ended job's unfinished
 *                                       tasks, one per line
 *   GET  /api/connections               the WebDAV connections
 *                                       (target.h): conn=<id>, name,
 *                                       url, user, password=set|unset,
 *                                       resume (never the password)
 *   PUT  /api/connections/{id}          name=, url=, user=[, password=];
 *                                       ?create=1 creates (409 exists),
 *                                       no flag edits (404 absent)
 *   POST /api/connections/{id}/test     the probe: {"ok", resume|error}
 *   DELETE /api/connections/{id}        {"ok":true}
 *   GET|PUT /api/target                 deprecated alias for id
 *                                       "default"; POST /api/target/test
 *                                       its probe (target.h)
 *
 * Every file written goes to <file>.tmp and is renamed over it: a GET
 * racing a write gets the old file or the new one. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* accept4 */
#endif
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <time.h>

#include "body.h"
#include "control.h"
#include "focusmap.h"
#include "ft_dmax_text.h"
#include "ft_emulsion.h"
#include "ft_focus.h"
#include "ft_focus_io.h"
#include "ft_focus_text.h"
#include "ft_focusmap.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_plan.h"
#include "ft_print_file.h"
#include "ft_version.h"
#include "http.h"
#include "io_host.h"
#include "io_scsi.h"
#include "outputs.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_queue.h"
#include "scanner.h"
#include "target.h"
#include "task.h"
#include "tls.h"

/* the lamp every queue scan uses (ft's jobs) */
#define QUEUE_LAMP 255
/* a strip.focus at its longest (the page's text; Sancho keeps it) */
#define STRIP_FOCUS_MAX 4096
/* the event stream's buffer: one snapshot and many lines */
#define EVENTS_BUFFER (256 * 1024)
/* the stream's keep-alive comes this often per alive_ms (a dead peer is
 * noticed within about two of them, plus the socket's send limit) */
#define HEARTBEATS_PER_ALIVE 3
/* the queue's event pump looks at least this often */
#define PUMP_WAIT_MS 1000
/* a data stream looks at its task and its peer at least this often */
#define DATA_WAIT_MS 250
/* a data stream that sends keeps its controller alive this often */
#define DATA_TOUCH_MS 1000

static const char *g_strips = "strips", *g_www = "www";
static const char* g_archive;
static ft_lens g_lens;
static pthread_mutex_t g_put_mu = PTHREAD_MUTEX_INITIALIZER;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_queue g_queue;
static sc_thread g_pump;
/* the TLS roots of an https target (--ca-file) */
static const char* g_ca_file = "/etc/ssl/certs/ca-certificates.crt";
/* an upload segment's retry budget (--target-give-up-ms; the archive
 * outputs take it) */
static uint32_t g_target_give_up_ms = 60000;
/* https on the port (--no-tls: plain). The fake is plain unless --tls;
 * built without TLS (Windows), always plain. */
#if defined(FTWEBD_TLS) && !defined(FTWEBD_FAKE)
static bool g_is_tls = true;
#else
static bool g_is_tls = false;
#endif

/* a job in progress: the connections' writes and test refuse */
static bool job_busy(void) { return sc_queue_has_job(&g_queue); }

static void sock_close(sock_t s) {
#ifdef _WIN32
  closesocket(s);
#else
  close(s);
#endif
}

/* s kept from any child process the platform might start */
static void sock_private(sock_t s) {
#ifdef _WIN32
  SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
#else
  int fl = fcntl(s, F_GETFD);
  if(fl >= 0) fcntl(s, F_SETFD, fl | FD_CLOEXEC);
#endif
}

/* a reply goes out at once: no Nagle wait for the client's delayed ACK */
static void sock_no_delay(sock_t s) {
  int one = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
}

static sock_t accept_private(sock_t ls) {
  sock_t c;
#if defined(__linux__) && defined(SOCK_CLOEXEC)
  c = accept4(ls, NULL, NULL, SOCK_CLOEXEC);
  if(c >= 0) {
    sock_no_delay(c);
    return c;
  }
  if(errno != ENOSYS) return c;
#endif
  c = accept(ls, NULL, NULL);
#ifdef _WIN32
  if(c != INVALID_SOCKET) {
#else
  if(c >= 0) {
#endif
    sock_private(c);
    sock_no_delay(c);
  }
  return c;
}

/* strip and file names: [A-Za-z0-9._-], 1..63 (Sancho's names), no
 * leading '.' */
static int name_ok(const char* s) {
  size_t i, n = strlen(s);
  if(n < 1 || n >= SC_TASK_NAME_MAX || s[0] == '.') return 0;
  for(i = 0; i < n; i++) {
    char c = s[i];
    if(!((c >= 'a' && c <= 'z') ||
         (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') ||
         c == '.' ||
         c == '_' ||
         c == '-'))
      return 0;
  }
  return 1;
}

static int is_dir(const char* p) {
  struct stat st;
  return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static long file_size(const char* p) {
  struct stat st;
  return stat(p, &st) == 0 && S_ISREG(st.st_mode) ? (long)st.st_size : -1;
}

static int make_dir(const char* p) {
#ifdef _WIN32
  return _mkdir(p) && errno != EEXIST ? -1 : 0;
#else
  return mkdir(p, 0777) && errno != EEXIST ? -1 : 0;
#endif
}

static void api_strips_list(http_conn* s) {
  char *b = malloc(HTTP_BODY_MAX), p[700], nm[160];
  size_t k = 0;
  DIR* d = opendir(g_strips);
  struct dirent* de;
  if(!b) {
    http_error(s, 500, "out of memory");
    if(d) closedir(d);
    return;
  }
  b[k++] = '[';
  while(d && (de = readdir(d)) != NULL) {
    if(!name_ok(de->d_name)) continue;
    snprintf(p, sizeof p, "%s/%s", g_strips, de->d_name);
    if(!is_dir(p) || k + 400 > HTTP_BODY_MAX) continue;
    json_esc(nm, sizeof nm, de->d_name);
    snprintf(p, sizeof p, "%s/%s/strip.job", g_strips, de->d_name);
    k += (size_t)snprintf(b + k, HTTP_BODY_MAX - k, "%s{\"name\":%s,\"job\":%s",
                          k > 1 ? "," : "", nm,
                          file_size(p) >= 0 ? "true" : "false");
    snprintf(p, sizeof p, "%s/%s/strip.png", g_strips, de->d_name);
    k += (size_t)snprintf(b + k, HTTP_BODY_MAX - k, ",\"png\":%s",
                          file_size(p) >= 0 ? "true" : "false");
    snprintf(p, sizeof p, "%s/%s/strip.print", g_strips, de->d_name);
    k += (size_t)snprintf(b + k, HTTP_BODY_MAX - k, ",\"print\":%s}",
                          file_size(p) >= 0 ? "true" : "false");
  }
  if(d) closedir(d);
  b[k++] = ']';
  http_send(s, 200, "application/json", b, k);
  free(b);
}

/* the landing page's choices (all four, or none: -> 0 with *text "")
 * as strip.scan's text; -1 with msg on a bad one */
static int scan_choices(const char* body, char* text, size_t cap, char* msg,
                        size_t mcap) {
  char type[16], ppi[16], holder[32], em[40], when[32], *end;
  int have = !http_param(body, "type", type, sizeof type) +
             !http_param(body, "ppi", ppi, sizeof ppi) +
             !http_param(body, "holder", holder, sizeof holder) +
             !http_param(body, "emulsion", em, sizeof em);
  uint32_t bins[6];
  double v;
  time_t now = time(NULL);
  text[0] = 0;
  if(have == 0) return 0;
  if(have != 4)
    return snprintf(msg, mcap,
                    "type, ppi, holder and emulsion go "
                    "together"),
           -1;
  char film[16], hid[40];
  bool has_film = !http_param(body, "film", film, sizeof film);
  bool has_hid = !http_param(body, "hid", hid, sizeof hid);
  bool is_archive = strcmp(type, "archive") == 0;
  if(!is_archive && strcmp(type, "quick") != 0)
    return snprintf(msg, mcap, "type: quick or archive"), -1;
  if(!is_archive && (has_film || has_hid))
    return snprintf(msg, mcap, "quick: no film or hid"), -1;
  if(is_archive && !(has_film && has_hid))
    return snprintf(msg, mcap, "archive: film and hid go with it"), -1;
  if(is_archive && strcmp(film, "bw") != 0 && strcmp(film, "colour") != 0)
    return snprintf(msg, mcap, "film: bw or colour"), -1;
  if(is_archive && !ft_is_focusmap_holder(hid))
    return snprintf(msg, mcap, "hid: 1..31 of A-Z a-z 0-9 . _ -"), -1;
  /* archive decision 3: the film fixes the ppi */
  const char* film_ppi =
    is_archive && strcmp(film, "bw") == 0 ? "6300" : "3150";
  if(is_archive && strcmp(ppi, film_ppi) != 0)
    return snprintf(msg, mcap, "ppi: %s is not %s's %s", ppi, film, film_ppi),
           -1;
  v = strtod(ppi, &end);
  if(end == ppi || *end || !ft_find_bins_for_ppi(v, bins))
    return snprintf(msg, mcap, "ppi: %s is out of the optics' range", ppi), -1;
  if(!ft_find_holder(holder))
    return snprintf(msg, mcap, "holder: no holder '%s'", holder), -1;
  if(!ft_find_emulsion(em))
    return snprintf(msg, mcap, "emulsion: no emulsion '%s'", em), -1;
  struct tm local;
  task_local_time(now, &local);
  strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &local);
  size_t used = (size_t)snprintf(text, cap,
                                 "type = %s\nppi = %s\nholder = %s\n"
                                 "emulsion = %s\ncreated = %s\n",
                                 type, ppi, holder, em, when);
  /* spec gap 5: the holder id (the focus map's) and the film */
  if(is_archive && used < cap)
    snprintf(text + used, cap - used, "film = %s\nholder_id = %s\n", film, hid);
  return 0;
}

static void api_strips_create(http_conn* s, const http_req* r) {
  char name[80], p[400], nm[160], scan[400], msg[120];
  const char* body = r->body ? r->body : "";
  FILE* f;
  if(http_param(body, "name", name, sizeof name) || !name_ok(name)) {
    http_error(s, 422,
               "a strip name is 1..63 of A-Z a-z 0-9 . _ - "
               "(not starting with .)");
    return;
  }
  if(scan_choices(body, scan, sizeof scan, msg, sizeof msg)) {
    http_error(s, 422, msg);
    return;
  }
  snprintf(p, sizeof p, "%s/%s", g_strips, name);
  if(make_dir(p)) {
    http_error(s, 500, "cannot create the folder");
    return;
  }
  if(scan[0]) {
    snprintf(p, sizeof p, "%s/%s/strip.scan", g_strips, name);
    f = fopen(p, "wb");
    if(!f || fputs(scan, f) < 0 || fclose(f)) {
      http_error(s, 500, "cannot write strip.scan");
      return;
    }
  }
  json_esc(nm, sizeof nm, name);
  http_json(s, 200, "{\"name\":%s}", nm);
}

/* strip.review: "<frame> pending|confirmed|skipped" lines; 0 or -1 with
 * msg naming the line */
static int review_ok(const char* b, size_t n, char* msg, size_t cap) {
  size_t at = 0;
  int ln = 0;
  while(at < n) {
    char line[64], word[16];
    size_t len = 0;
    int frame, k = -1;
    ln++;
    while(at < n && b[at] != '\n' && len + 1 < sizeof line)
      line[len++] = b[at++];
    line[len] = 0;
    if(at < n && b[at] != '\n')
      return snprintf(msg, cap, "line %d: too long", ln), -1;
    at++;
    if(!len) continue;
    if(sscanf(line, "%d %15s%n", &frame, word, &k) != 2 ||
       (size_t)k != len ||
       frame < 0 ||
       frame > 9999 ||
       (strcmp(word, "pending") &&
        strcmp(word, "confirmed") &&
        strcmp(word, "skipped")))
      return snprintf(msg, cap,
                      "line %d: '%.40s' is not <frame> "
                      "pending|confirmed|skipped",
                      ln, line),
             -1;
  }
  return 0;
}

/* strip.focus: the page's text, kept as it is: printable ASCII lines,
 * at most STRIP_FOCUS_MAX bytes; 0 or -1 with msg */
static int focus_text_ok(const char* b, size_t n, char* msg, size_t cap) {
  size_t i;
  if(n > STRIP_FOCUS_MAX)
    return snprintf(msg, cap, "strip.focus: at most %d bytes", STRIP_FOCUS_MAX),
           -1;
  for(i = 0; i < n; i++)
    if(b[i] != '\n' && (b[i] < ' ' || b[i] > '~'))
      return snprintf(msg, cap, "strip.focus: printable ASCII lines only"), -1;
  return 0;
}

/* the next line starting with '@' at or after at (the start of a section);
 * n when there is none */
static size_t next_section(const char* b, size_t n, size_t at) {
  size_t p = at;
  for(;;) {
    size_t end = p;
    while(end < n && b[end] != '\n') end++;
    if(end > p && b[p] == '@') return p;
    if(end >= n) return n;
    p = end + 1;
  }
}

/* strip.undo: sections, each a header line ("@undo <pos> <when> <op>
 * <frames>", "@redo ..." or "@state <when>") and then that snapshot's
 * strip.job text, which must parse. Empty is a valid (cleared) stack. */
static int undo_ok(const char* b, size_t n, char* msg, size_t cap) {
  static ft_job j;
  ft_err e;
  size_t at = 0;
  int entries = 0;
  if(n > 0 && b[0] != '@') {
    return snprintf(msg, cap, "entry 1: no @undo, @redo or @state header"), -1;
  }
  while(at < n) {
    size_t next = next_section(b, n, at + 1), head_end = at, text_at;
    char head[160], stack[8], when[40], op[16], *rest;
    int pos = 0, used = 0;
    while(head_end < n && b[head_end] != '\n') head_end++;
    if(head_end - at >= sizeof head) {
      return snprintf(msg, cap, "entry %d: header too long", entries + 1), -1;
    }
    memcpy(head, b + at, head_end - at);
    head[head_end - at] = 0;
    text_at = head_end < n ? head_end + 1 : n;
    if(strncmp(head, "@state ", 7) == 0) {
      if(sscanf(head, "@state %39s %n", when, &used) != 1 ||
         used != (int)strlen(head)) {
        return snprintf(msg, cap, "entry %d: bad @state header", entries + 1),
               -1;
      }
    } else if(sscanf(head, "@%7s %d %39s %15s %n", stack, &pos, when, op,
                     &used) == 4 &&
              (strcmp(stack, "undo") == 0 || strcmp(stack, "redo") == 0) &&
              pos >= 1 &&
              pos <= 50) {
      /* the header's numbers: digits and spaces, then optionally
       * " started" and the numbers started since the edit (review.js
       * undoFile) */
      rest = head + used;
      while(*rest == ' ' || (*rest >= '0' && *rest <= '9')) rest++;
      if(strncmp(rest, "started", 7) == 0 &&
         (rest == head + used || rest[-1] == ' '))
        rest += 7;
      for(; *rest; rest++) {
        if(*rest != ' ' && (*rest < '0' || *rest > '9')) {
          return snprintf(msg, cap, "entry %d: bad frame list", entries + 1),
                 -1;
        }
      }
    } else {
      return snprintf(msg, cap, "entry %d: bad header %s", entries + 1, head),
             -1;
    }
    if(ft_parse_job(&j, b + text_at, next - text_at, &e)) {
      /* keep room for "entry <n>: " (at most 19 bytes) in cap */
      return snprintf(msg, cap, "entry %d: %.*s", entries + 1,
                      (int)(cap > 20 ? cap - 20 : 0), e.message),
             -1;
    }
    entries++;
    at = next;
  }
  return 0;
}

/* the body checked by the C that reads the file (the job also against
 * this scanner's optics), then kept as dir/name */
static void api_put(http_conn* s, const char* dir, const char* name,
                    const http_req* r) {
  static ft_job j;
  static ft_print_file pf;
  const char* body = r->body ? r->body : "";
  char p[400], m[120];
  ft_err e;
  int rc;
  pthread_mutex_lock(&g_put_mu);
  if(strcmp(name, "strip.review") == 0
       ? review_ok(body, r->nbody, e.message, sizeof e.message)
     : strcmp(name, "strip.focus") == 0
       ? focus_text_ok(body, r->nbody, e.message, sizeof e.message)
     : strcmp(name, "strip.undo") == 0
       ? undo_ok(body, r->nbody, e.message, sizeof e.message)
     : strcmp(name, "strip.print") != 0
       ? ft_parse_job(&j, body, r->nbody, &e) ||
           ft_validate_job(&j, &g_lens, &e)
       : ft_parse_print_file(body, r->nbody, &pf, &e)) {
    pthread_mutex_unlock(&g_put_mu);
    http_error(s, 422, e.message);
    return;
  }
  snprintf(p, sizeof p, "%s/%s", dir, name);
  rc = task_write_file(p, body, r->nbody); /* a GET: old or new */
  pthread_mutex_unlock(&g_put_mu);
  snprintf(m, sizeof m, "cannot write %s", name);
  if(rc)
    http_error(s, 500, m);
  else
    http_json(s, 200, "{\"ok\":true}");
}

/* the files the page writes (PUT, checked) */
static int kept_file(const char* f) {
  return strcmp(f, "strip.job") == 0 ||
         strcmp(f, "strip.print") == 0 ||
         strcmp(f, "strip.preview.job") == 0 ||
         strcmp(f, "strip.review") == 0 ||
         strcmp(f, "strip.focus") == 0 ||
         strcmp(f, "strip.undo") == 0;
}

/* path split on '/' (empty segments skipped): seg[0..n) point into a
 * copy; -1 past max. No strtok: a thread serves each connection */
static int split(const char* path, char* copy, size_t cap, char** seg,
                 int max) {
  int n = 0;
  char* p;
  snprintf(copy, cap, "%s", path);
  for(p = copy; *p;) {
    if(*p == '/') {
      *p++ = 0;
      continue;
    }
    if(n == max) return -1;
    seg[n++] = p;
    while(*p && *p != '/') p++;
  }
  return n;
}

/* a task id from the path: 1..UINT32_MAX, digits only; 0: not one */
static uint32_t task_id(const char* text) {
  uint64_t id = 0;
  if(*text == 0 || strlen(text) > 10) return 0;
  for(; *text; text++) {
    if(*text < '0' || *text > '9') return 0;
    id = id * 10 + (uint64_t)(*text - '0');
  }
  return id > UINT32_MAX ? 0 : (uint32_t)id;
}

static void api_session_claim(http_conn* s, const http_req* r) {
  char force[8], attach[8];
  control_grant grant;
  bool is_force = http_param(r->query, "force", force, sizeof force) == 0 &&
                  strcmp(force, "1") == 0;
  bool is_attach = http_param(r->query, "attach", attach, sizeof attach) == 0 &&
                   strcmp(attach, "1") == 0;
  if(control_claim(r->token, is_force, is_attach, &grant) != 0) {
    http_error(s, 500, "no random bytes for a token");
    return;
  }
  switch(grant.result) {
    case SC_CLAIM_GRANTED:
    case SC_CLAIM_END_JOB_THEN_GRANTED:
      http_json(s, 200, "{\"token\":\"%s\",\"epoch\":%" PRIu32 "}", grant.token,
                grant.epoch);
      break;
    case SC_CLAIM_HELD:
      http_error(s, 409, "held");
      break;
    case SC_CLAIM_BUSY:
      http_error(s, 409, "busy");
      break;
  }
}

static void api_session_release(http_conn* s, const http_req* r) {
  switch(control_release(r->token)) {
    case SC_RELEASE_DONE:
      http_json(s, 200, "{\"ok\":true}");
      break;
    case SC_RELEASE_BUSY:
      http_error(s, 409, "busy");
      break;
    case SC_RELEASE_NOT_CONTROLLER:
      http_error(s, 403, "not the controller");
      break;
  }
}

static void api_session_detach(http_conn* s, const http_req* r) {
  char reason[SC_REASON_MAX];
  switch(control_detach(r->token, reason)) {
    case CONTROL_DETACHED:
      http_json(s, 200, "{\"ok\":true}");
      break;
    case CONTROL_DETACH_NOT_CONTROLLER:
      http_error(s, 403, "not the controller");
      break;
    case CONTROL_DETACH_REFUSED:
      http_error(s, 409, reason);
      break;
  }
}

static void api_tasks_list(http_conn* s) {
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  static char text[BODY_SNAPSHOT_MAX];
  static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
  sc_queue_status status;
  pthread_mutex_lock(&mu);
  uint32_t count = sc_queue_snapshot(&g_queue, tasks, &status);
  int32_t length = body_write_snapshot(task_events_top(), tasks, count, &status,
                                       text, sizeof text);
  if(length < 0)
    http_error(s, 500, "snapshot too long");
  else
    http_send(s, 200, "application/json", text, (size_t)length);
  pthread_mutex_unlock(&mu);
}

static void api_task_add(http_conn* s, const http_req* r) {
  static sc_task task;
  static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
  char reason[SC_REASON_MAX], dir[OUTPUTS_PATH_MAX];
  uint32_t id = SC_NO_TASK;
  pthread_mutex_lock(&mu);
  if(body_parse_task(r->body ? r->body : "", r->nbody, &task, reason) != 0) {
    pthread_mutex_unlock(&mu);
    http_error(s, 422, reason);
    return;
  }
  snprintf(dir, sizeof dir, "%s/%s", g_strips, task.strip);
  if(!name_ok(task.strip) || !is_dir(dir)) {
    pthread_mutex_unlock(&mu);
    http_error(s, 404, "no such strip");
    return;
  }
  if(task.kind == SC_TASK_ARCHIVE &&
     task.output == SC_OUTPUT_LOCAL &&
     g_archive == NULL) {
    pthread_mutex_unlock(&mu);
    http_error(s, 422, "no archive folder (ftwebd --archive)");
    return;
  }
  /* a connection task needs a saved, tested connection (plan A2). The
   * page checks the row first; here is what the job cannot know. */
  if(task.kind == SC_TASK_ARCHIVE && task.output == SC_OUTPUT_CONNECTION) {
    sc_target copy;
    char why[SC_REASON_MAX];
    const char* said = NULL;
    if(target_connection_get(task.connection, &copy) != 0) {
      snprintf(why, sizeof why, "conn: %s: no such connection",
               task.connection);
      said = why;
    } else if(copy.url[0] == 0) {
      snprintf(why, sizeof why, "conn: %s has no url (settings)",
               task.connection);
      said = why;
    } else if(copy.resume == SC_RESUME_UNTESTED) {
      snprintf(why, sizeof why, "conn: %s not tested (settings: Test)",
               task.connection);
      said = why;
    }
    if(said != NULL) {
      pthread_mutex_unlock(&mu);
      http_error(s, 422, said);
      return;
    }
  }
  sc_add_result result = sc_queue_add(&g_queue, &task, &id, reason);
  pthread_mutex_unlock(&mu);
  switch(result) {
    case SC_ADD_QUEUED:
      http_json(s, 202, "{\"id\":%" PRIu32 "}", id);
      break;
    case SC_ADD_BAD:
    case SC_ADD_UNSAFE:
      http_error(s, 422, reason);
      break;
    case SC_ADD_NAME_EXISTS:
    case SC_ADD_DETACHED:
      http_error(s, 409, reason);
      break;
    case SC_ADD_FULL:
      http_error(s, 507, reason);
      break;
  }
}

static void api_task_focus(http_conn* s, uint32_t id, const http_req* r) {
  char reason[SC_REASON_MAX];
  sc_focus answer;
  if(body_parse_focus(r->body ? r->body : "", r->nbody, &answer, reason) != 0) {
    http_error(s, 422, reason);
    return;
  }
  switch(sc_queue_answer_focus(&g_queue, id, &answer, reason)) {
    case SC_ANSWER_ACCEPTED:
      http_json(s, 200, "{\"ok\":true}");
      break;
    case SC_ANSWER_UNKNOWN:
      http_error(s, 404, "no such task");
      break;
    case SC_ANSWER_NOT_WAITING:
      http_error(s, 409, "not waiting");
      break;
    case SC_ANSWER_BAD:
      http_error(s, 422, "focus: an offset or 1..8 offsets");
      break;
    case SC_ANSWER_TOO_MANY_CROPS:
      http_error(s, 422, "focus: more than 8 crops in all");
      break;
    case SC_ANSWER_UNSAFE:
      http_error(s, 422, reason);
      break;
  }
}

static void api_task_delete(http_conn* s, uint32_t id) {
  switch(sc_queue_delete(&g_queue, id)) {
    case SC_DELETE_DROPPED:
      http_json(s, 200, "{\"ok\":true,\"was\":\"dropped\"}");
      break;
    case SC_DELETE_STOPPING:
      http_json(s, 200, "{\"ok\":true,\"was\":\"stopping\"}");
      break;
    case SC_DELETE_UNKNOWN:
      http_error(s, 404, "no such task");
      break;
  }
}

/* The event stream: the latest queue and session events (or those
 * after since), then each as it comes; a keep-alive comment when
 * nothing was sent for a while. Ends when a send fails (the socket's
 * limits bound a dead peer) or ftwebd stops. A controller's stream
 * keeps it alive meanwhile. */
static void api_events(http_conn* s, const http_req* r) {
  static const char keepalive[] = ": keepalive\n\n";
  char v[24];
  uint64_t since = TASK_EVENTS_FRESH;
  uint32_t heartbeat_ms = control_alive_ms() / HEARTBEATS_PER_ALIVE;
  if(http_param(r->query, "since", v, sizeof v) == 0)
    since = strtoull(v, NULL, 10);
  if(r->last_event_id[0]) since = strtoull(r->last_event_id, NULL, 10);
  char* buf = malloc(EVENTS_BUFFER);
  if(!buf) {
    http_error(s, 500, "out of memory");
    return;
  }
  bool is_controller = control_stream_opened(r->token);
  http_sse_limits(s, heartbeat_ms);
  if(http_sse_head(s) == 0) {
    uint32_t sent_ms = control_now_ms();
    for(;;) {
      long n = task_events_read(&since, buf, EVENTS_BUFFER, heartbeat_ms);
      if(n < 0) break;
      if(n > 0) {
        /* safe: n > 0 */
        if(http_send_all(s, buf, (size_t)n)) break;
        sent_ms = control_now_ms();
        continue;
      }
      if(control_now_ms() - sent_ms < heartbeat_ms) continue;
      if(http_send_all(s, keepalive, sizeof keepalive - 1)) break;
      sent_ms = control_now_ms();
    }
  }
  if(is_controller) control_stream_closed(r->token);
  free(buf);
}

/* task id's kind and state from the snapshot; false: no such task */
static bool find_task(uint32_t id, sc_task_kind* kind, sc_task_state* state) {
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
  bool is_found = false;
  pthread_mutex_lock(&mu);
  uint32_t count = sc_queue_snapshot(&g_queue, tasks, NULL);
  for(uint32_t i = 0; i < count; i++) {
    if(tasks[i].id != id) continue;
    *kind = tasks[i].kind;
    *state = tasks[i].state;
    is_found = true;
  }
  pthread_mutex_unlock(&mu);
  return is_found;
}

static bool is_ended(sc_task_state state) {
  switch(state) {
    case SC_TASK_QUEUED:
    case SC_TASK_RUNNING:
    case SC_TASK_WAITING:
      return false;
    case SC_TASK_DONE:
    case SC_TASK_FAILED:
    case SC_TASK_STOPPED:
      return true;
  }
  return true;
}

/* A query's number. */
typedef enum { QUERY_GIVEN, QUERY_ABSENT, QUERY_BAD } query_number;

/* a u32 from the query's key into *value (absent: fallback) */
static query_number query_u32(const char* query, const char* key,
                              uint32_t fallback, uint32_t* value) {
  char v[16], *end;
  *value = fallback;
  if(http_param(query, key, v, sizeof v) != 0) return QUERY_ABSENT;
  if(v[0] < '0' || v[0] > '9') return QUERY_BAD;
  unsigned long long n = strtoull(v, &end, 10);
  if(*end != 0 || n > UINT32_MAX) return QUERY_BAD;
  *value = (uint32_t)n;
  return QUERY_GIVEN;
}

/* GET /api/tasks/{id}/data?from=N: the records as they come (see the
 * wire in sc_data.h), one long response without a length that ends
 * when the task has ended and its last record went out, when a newer
 * reader takes over, or when the peer goes. Sending keeps the
 * controller alive; an idle stream does not (only the event stream and
 * requests do), so a dead peer cannot hold the session. */
static void api_task_data(http_conn* s, uint32_t id, const http_req* r) {
  static const char head[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/octet-stream\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n\r\n";
  sc_data* data = outputs_data();
  sc_task_kind kind;
  sc_task_state state;
  uint32_t cursor;
  if(query_u32(r->query, "from", 0, &cursor) == QUERY_BAD) {
    http_error(s, 422, "from: a record index 0..4294967295");
    return;
  }
  if(find_task(id, &kind, &state) == false) {
    http_error(s, 404, "no such task");
    return;
  }
  if(kind == SC_TASK_ARCHIVE) {
    http_error(s, 409, "an archive task has no data stream");
    return;
  }
  uint32_t reader = sc_data_attach(data, id, cursor);
  size_t length;
  uint8_t* record = malloc(SC_DATA_RECORD_MAX);
  if(record == NULL) {
    http_error(s, 500, "out of memory");
    return;
  }
  /* an ended task whose records are not in the ring, or not from
   * cursor on (acked by an earlier reader: the read moved past them):
   * gone */
  uint32_t from = cursor;
  sc_data_read_result got = sc_data_read(data, id, reader, &cursor, record,
                                         SC_DATA_RECORD_MAX, &length, 0);
  bool is_moved = got == SC_DATA_NOTHING && cursor != from;
  if((got == SC_DATA_ELSEWHERE || is_moved) && is_ended(state)) {
    free(record);
    http_error(s, 410, "the task's records are gone");
    return;
  }
  http_sse_limits(s, control_alive_ms());
  if(http_send_all(s, head, sizeof head - 1) != 0) got = SC_DATA_REPLACED;
  uint32_t touched_ms = control_now_ms();
  bool is_last_look = false;
  for(;;) {
    if(got == SC_DATA_GOT) {
      if(http_send_all(s, (const char*)record, length) != 0) break;
      if(control_now_ms() - touched_ms >= DATA_TOUCH_MS) {
        control_touch(r->token);
        touched_ms = control_now_ms();
      }
    } else if(got == SC_DATA_REPLACED || is_last_look || http_peer_closed(s)) {
      break;
    } else if(find_task(id, &kind, &state) == false || is_ended(state)) {
      /* ended: what came before the end still goes, then the end */
      is_last_look = true;
      got = sc_data_read(data, id, reader, &cursor, record, SC_DATA_RECORD_MAX,
                         &length, 0);
      continue;
    }
    got = sc_data_read(data, id, reader, &cursor, record, SC_DATA_RECORD_MAX,
                       &length, DATA_WAIT_MS);
  }
  free(record);
}

/* POST /api/tasks/{id}/ack?record=N */
static void api_task_ack(http_conn* s, uint32_t id, const http_req* r) {
  uint32_t record;
  if(query_u32(r->query, "record", 0, &record) != QUERY_GIVEN) {
    http_error(s, 422, "record: a record index 0..4294967295");
    return;
  }
  if(sc_data_ack(outputs_data(), id, record) == false) {
    http_error(s, 410, "the ring holds no records of this task");
    return;
  }
  http_json(s, 200, "{\"ok\":true}");
}

/* the watchdog: no page alive, the ring's unsaved data goes */
static void drop_data(void) { sc_data_drop(outputs_data()); }

/* sc_data: a push nobody read for SC_DATA_READER_TIMEOUT_MS; the task
 * stops as the page's Stop would (DELETE /api/tasks/{id}) */
static void stop_unread(void* context, uint32_t task) {
  (void)context;
  fprintf(stderr, "ftwebd: task %" PRIu32 ": no reader: it stops\n", task);
  sc_queue_delete(&g_queue, task);
}

static void api_focus_put(http_conn* s, const http_req* r) {
  ft_lens lens;
  ft_err e;
  const char* body = r->body ? r->body : "";
  if(ft_parse_lens(&lens, body, r->nbody, &e) != 0) {
    http_error(s, 422, e.message);
    return;
  }
  if(task_write_file("focus.txt", body, r->nbody) != 0) {
    http_error(s, 500, "cannot write focus.txt");
    return;
  }
  http_json(s, 200, "{\"ok\":true}");
}

static void api_dmax_put(http_conn* s, const http_req* r) {
  ft_dmax_table table;
  ft_err e;
  const char* body = r->body ? r->body : "";
  if(ft_parse_dmax_table(&table, body, r->nbody, &e) != 0) {
    http_error(s, 422, e.message);
    return;
  }
  if(task_write_file("dmax.txt", body, r->nbody) != 0) {
    http_error(s, 500, "cannot write dmax.txt");
    return;
  }
  http_json(s, 200, "{\"ok\":true}");
}

static void api_ledger_get(http_conn* s) {
  size_t capacity = SC_LEDGER_LINES * SC_LEDGER_LINE_MAX + 1;
  char* text = malloc(capacity);
  if(text == NULL) {
    http_error(s, 500, "out of memory");
    return;
  }
  size_t length = sc_ledger_text(&g_ledger, text, capacity);
  http_send(s, 200, "text/plain; charset=utf-8", text,
            length < capacity ? length : capacity - 1);
  free(text);
}

static void api_ledger_put(http_conn* s, uint32_t id, const http_req* r) {
  char reason[BODY_REASON_MAX], stats[SC_LEDGER_STATS_MAX];
  if(body_parse_stats(r->body ? r->body : "", r->nbody, stats, reason) != 0) {
    http_error(s, 422, reason);
    return;
  }
  switch(sc_ledger_add_stats(&g_ledger, id, stats)) {
    case SC_STATS_ADDED:
      http_json(s, 200, "{\"ok\":true}");
      break;
    case SC_STATS_PENDING:
      http_json(s, 202, "{\"ok\":true,\"pending\":true}");
      break;
    case SC_STATS_UNKNOWN:
      http_error(s, 404, "no such task in the ledger");
      break;
    case SC_STATS_ALREADY:
      http_error(s, 409, "stats already");
      break;
    case SC_STATS_BAD:
      http_error(s, 422, "stats: 1..159 printable characters, no '\"'");
      break;
    case SC_STATS_NOT_STORED:
      http_error(s, 500, "cannot write the ledger");
      break;
  }
}

/* The routes a viewer (no token) may use. */
static bool is_viewer_route(int n, char** seg, const char* method) {
  bool is_get = strcmp(method, "GET") == 0;
  bool is_post = strcmp(method, "POST") == 0;
  if(n <= 1) return true;
  if(n == 2 &&
     is_get &&
     (strcmp(seg[1], "status") == 0 ||
      strcmp(seg[1], "scans") == 0 ||
      strcmp(seg[1], "tasks") == 0 ||
      strcmp(seg[1], "ledger") == 0 ||
      strcmp(seg[1], "strips") == 0))
    return true;
  if(n == 3 &&
     is_get &&
     strcmp(seg[1], "tasks") == 0 &&
     strcmp(seg[2], "events") == 0)
    return true;
  return n == 2 && is_post && strcmp(seg[1], "session") == 0;
}

static void route_strips(http_conn* s, http_req* r, int n, char** seg, int get,
                         int post, int put, int del) {
  char dir[300], p[600];
  if(n == 2 && get) {
    api_strips_list(s);
    return;
  }
  if(n == 2 && post) {
    api_strips_create(s, r);
    return;
  }
  if(n < 4 || !name_ok(seg[2])) {
    http_error(s, 404, "not found");
    return;
  }
  snprintf(dir, sizeof dir, "%s/%s", g_strips, seg[2]);
  if(!is_dir(dir)) {
    http_error(s, 404, "no such strip");
    return;
  }
  if(n == 4 && kept_file(seg[3]) && get) {
    snprintf(p, sizeof p, "%s/%s", dir, seg[3]);
    http_file(s, p);
  } else if(n == 4 && kept_file(seg[3]) && put)
    api_put(s, dir, seg[3], r);
  /* strip.scan: the landing page's choices, read only (POST /api/strips
   * writes it) */
  else if(n == 4 && strcmp(seg[3], "strip.scan") == 0 && get) {
    snprintf(p, sizeof p, "%s/strip.scan", dir);
    http_file(s, p);
  } else if(n == 4 && strcmp(seg[3], "strip.resume") == 0 && get) {
    snprintf(p, sizeof p, "%s/strip.resume", dir);
    http_file(s, p);
  } else if(n == 4 && strcmp(seg[3], "strip.resume") == 0 && del) {
    snprintf(p, sizeof p, "%s/strip.resume", dir);
    if(remove(p) != 0)
      http_error(s, 404, "no such file");
    else
      http_json(s, 200, "{\"ok\":true}");
  } else
    http_error(s, 404, "not found");
}

static void route_tasks(http_conn* s, http_req* r, int n, char** seg, int get,
                        int post, int put, int del) {
  if(n == 2 && get) {
    api_tasks_list(s);
    return;
  }
  if(n == 2 && post) {
    api_task_add(s, r);
    return;
  }
  if(n == 2 && del) {
    char st[16];
    if(http_param(r->query, "state", st, sizeof st) ||
       strcmp(st, "queued") != 0) {
      http_error(s, 422, "DELETE /api/tasks?state=queued only");
      return;
    }
    http_json(s, 200, "{\"dropped\":%" PRIu32 "}",
              sc_queue_clear_queued(&g_queue));
    return;
  }
  if(n == 3 && strcmp(seg[2], "events") == 0 && get) {
    api_events(s, r);
    return;
  }
  uint32_t id = n >= 3 ? task_id(seg[2]) : 0;
  if(id == 0) {
    http_error(s, 404, "not found");
    return;
  }
  if(n == 3 && del)
    api_task_delete(s, id);
  else if(n == 4 && strcmp(seg[3], "focus") == 0 && put)
    api_task_focus(s, id, r);
  else if(n == 4 && strcmp(seg[3], "data") == 0 && get)
    api_task_data(s, id, r);
  else if(n == 4 && strcmp(seg[3], "ack") == 0 && post)
    api_task_ack(s, id, r);
  else
    http_error(s, 404, "not found");
}

static void route(http_req* r) {
  http_conn* s = r->s;
  char copy[512], *seg[8], p[600];
  int n = split(r->path, copy, sizeof copy, seg, 8);
  int get = strcmp(r->method, "GET") == 0;
  int post = strcmp(r->method, "POST") == 0;
  int put = strcmp(r->method, "PUT") == 0;
  int del = strcmp(r->method, "DELETE") == 0;

  if(n < 0) {
    http_error(s, 404, "not found");
    return;
  }
  if(n <= 1 && (n == 0 || name_ok(seg[0]))) { /* the page's files */
    snprintf(p, sizeof p, "%s/%s", g_www, n ? seg[0] : "index.html");
    if(get)
      http_static(s, p, r->if_none_match);
    else
      http_error(s, 405, "GET only");
    return;
  }
  if(n < 2 || strcmp(seg[0], "api") != 0) {
    http_error(s, 404, "not found");
    return;
  }
  /* any request with the controller's token keeps it alive; the rest
   * of the routes need it */
  control_check check = control_touch(r->token);
  if(is_viewer_route(n, seg, r->method) == false) {
    switch(check) {
      case CONTROL_OK:
        break;
      case CONTROL_NO_TOKEN:
        http_error(s, 401, "no token: claim the session first");
        return;
      case CONTROL_WRONG_TOKEN:
        http_error(s, 403, "not the controller");
        return;
    }
  }
  if(n == 2 && strcmp(seg[1], "session") == 0 && (post || del)) {
    if(post)
      api_session_claim(s, r);
    else
      api_session_release(s, r);
    return;
  }
  if(n == 3 &&
     strcmp(seg[1], "session") == 0 &&
     strcmp(seg[2], "detach") == 0 &&
     post) {
    api_session_detach(s, r);
    return;
  }
  if(n == 2 && strcmp(seg[1], "focus.txt") == 0 && (get || put)) {
    if(get)
      http_file(s, "focus.txt");
    else
      api_focus_put(s, r);
    return;
  }
  if(n == 2 && strcmp(seg[1], "dmax.txt") == 0 && (get || put)) {
    if(get)
      http_file(s, "dmax.txt");
    else
      api_dmax_put(s, r);
    return;
  }
  if(n == 2 && strcmp(seg[1], "status") == 0 && get) {
    http_json(s, 200, "{\"version\":\"%s\"}", FT_VERSION);
    return;
  }
  if(n == 2 && strcmp(seg[1], "scans") == 0 && get) {
    http_json(s, 200, "[]");
    return;
  }
  if(strcmp(seg[1], "focusmap") == 0) {
    focusmap_route(&g_focusmap, s, r, n, seg, get, put, post);
    return;
  }
  if(strcmp(seg[1], "ledger") == 0) {
    uint32_t id = n == 3 ? task_id(seg[2]) : 0;
    if(n == 2 && get)
      api_ledger_get(s);
    else if(n == 3 && put && id != 0)
      api_ledger_put(s, id, r);
    else
      http_error(s, 404, "not found");
    return;
  }
  if(strcmp(seg[1], "strips") == 0) {
    route_strips(s, r, n, seg, get, post, put, del);
    return;
  }
  if(strcmp(seg[1], "target") == 0 || strcmp(seg[1], "connections") == 0) {
    target_route(s, r, n, seg, get, put, post, del);
    return;
  }
  if(strcmp(seg[1], "tasks") == 0) {
    route_tasks(s, r, n, seg, get, post, put, del);
    return;
  }
  http_error(s, 404, "not found");
}

/* plain http on the https port: the same URL as https (Host as the
 * browser sent it, with the port) */
static void redirect_https(http_req* r) {
  char location[1300];
  if(r->host[0] == 0 || strpbrk(r->host, " \t/\\") != NULL) {
    http_error(r->s, 400, "no Host: use https://");
    return;
  }
  snprintf(location, sizeof location, "https://%s%s", r->host, r->target);
  http_redirect(r->s, location);
}

static void* serve(void* arg) {
  http_conn c = {*(sock_t*)arg, &http_plain_io, NULL};
  http_req r;
  bool is_plain_on_tls = false;
  free(arg);
  if(g_is_tls) {
    switch(tls_open(&c)) {
      case TLS_OPENED:
        break;
      case TLS_PLAIN:
        is_plain_on_tls = true;
        break;
      case TLS_FAILED:
        sock_close(c.s);
        return NULL;
    }
  }
  memset(&r, 0, sizeof r);
  r.s = &c;
  int code = http_read(&r);
  if(code)
    http_error(r.s, code, "bad request");
  else if(is_plain_on_tls)
    redirect_https(&r);
  else
    route(&r);
  http_free(&r);
  tls_close(&c);
  sock_close(c.s);
  return NULL;
}

static void usage(void) {
  fprintf(stderr,
          "usage: ftwebd [--port 8080] [--strips strips] [--www www]\n"
          "              [--archive dir] [--microcode file]"
          " [--session-alive-ms 30000]\n"
          "              [--ca-file pem] [--target-give-up-ms 60000]\n"
          "              [--tls-dir .] [--no-tls]\n"
          "       ftwebd --version\n");
}

static void load_lens(void) {
  FILE* f = fopen("focus.txt", "r");
  ft_err e;
  g_lens = ft_lens_default;
  if(!f) {
    printf("focus.txt: none; the built-in curve\n");
    return;
  }
  if(ft_read_lens(&g_lens, f, &e)) {
    fprintf(stderr, "focus.txt: %s; using the built-in curve\n", e.message);
    g_lens = ft_lens_default;
  } else {
    printf("focus.txt: this scanner's fit\n");
  }
  fclose(f);
}

/* ftio's words while it starts */
static void say_start(void* context, const char* text) {
  (void)context;
  fprintf(stderr, "ftwebd: %s", text);
}

/* The pump: every change of the queue as a "queue" event; the focus
 * map stored at each job's end. */
static void pump(void* argument) {
  static sc_task_status tasks[SC_QUEUE_SLOTS];
  sc_queue_status status;
  uint64_t seen = 0;
  uint32_t newest_id = 0;
  bool is_first = true, had_job = false;
  (void)argument;
  for(;;) {
    uint32_t count = sc_queue_snapshot(&g_queue, tasks, &status);
    if(is_first || status.revision != seen) {
      task_event_queue(tasks, count, &status);
      seen = status.revision;
      is_first = false;
    }
    /* a task newer than any seen is a job, even one that came and went
     * between two looks */
    if(count > 0 && tasks[count - 1].id > newest_id) {
      newest_id = tasks[count - 1].id;
      had_job = true;
    }
    /* the job's end (the queue empty again): the focus map stored once
     * (spec 8; a failed store stays dirty, tried at the next end) */
    bool has_job = sc_queue_has_job(&g_queue);
    if(had_job && !has_job) sc_focusmap_flush(&g_focusmap);
    had_job = has_job;
    sc_queue_wait_for_change(&g_queue, seen, PUMP_WAIT_MS);
  }
}

/* Stops cleanly: the watchdog, then the queue (a running scan aborted,
 * the scanner parked), then the streams; exits 0, or 1 when the park
 * failed. */
static void stop_and_exit(void) {
  fprintf(stderr, "ftwebd: stopping\n");
  control_stop();
  int32_t parked = sc_queue_stop(&g_queue);
  sc_focusmap_flush(&g_focusmap);
  task_events_stop();
  scanner_close();
  fprintf(stderr, "ftwebd: stopped%s\n",
          parked == 0 ? "" : " (the park failed)");
  fflush(stdout);
  fflush(stderr);
  exit(parked == 0 ? 0 : 1);
}

#ifdef _WIN32
static BOOL WINAPI on_console_event(DWORD event) {
  (void)event;
  stop_and_exit();
  return TRUE;
}

/* nothing to block on Windows: the handler comes with catch_stop */
static int block_stop(void) { return 0; }

/* Ctrl+C, Ctrl+Break, closing the console: stop_and_exit (once
 * everything it stops is running). 0 or -1 */
static int catch_stop(void) {
  return SetConsoleCtrlHandler(on_console_event, TRUE) ? 0 : -1;
}
#else
static sigset_t g_stop_signals;

static void* wait_for_stop(void* argument) {
  int signal_number;
  (void)argument;
  while(sigwait(&g_stop_signals, &signal_number) != 0) {
  }
  stop_and_exit();
  return NULL;
}

/* SIGINT and SIGTERM blocked in every thread (before any starts: a
 * signal during SG_IO orphans the command); one that comes stays
 * pending until catch_stop's thread takes it. 0 or -1 */
static int block_stop(void) {
  sigemptyset(&g_stop_signals);
  sigaddset(&g_stop_signals, SIGINT);
  sigaddset(&g_stop_signals, SIGTERM);
  return pthread_sigmask(SIG_BLOCK, &g_stop_signals, NULL) != 0 ? -1 : 0;
}

/* One thread takes them: stop_and_exit. Started once everything it
 * stops is running (it reads their state). 0 or -1 */
static int catch_stop(void) {
  pthread_t thread;
  if(pthread_create(&thread, NULL, wait_for_stop, NULL) != 0) return -1;
  pthread_detach(thread);
  return 0;
}
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
  WSADATA wsa;
#endif
  const char* microcode = NULL;
  const char* tls_dir = ".";
  struct sockaddr_in a;
  sock_t ls;
  int i, port = 8080, one = 1;
  long alive_ms = SC_SESSION_ALIVE_MS, give_up_ms = 60000;

  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ftwebd %s\n", FT_VERSION);
    return 0;
  }
  for(i = 1; i < argc; i++) {
    /* the flags without a value */
    if(strcmp(argv[i], "--no-tls") == 0) {
      g_is_tls = false;
      continue;
    }
#if defined(FTWEBD_TLS) && defined(FTWEBD_FAKE)
    if(strcmp(argv[i], "--tls") == 0) {
      g_is_tls = true;
      continue;
    }
#endif
    if(i + 1 >= argc) {
      usage();
      return 2;
    }
    if(strcmp(argv[i], "--port") == 0)
      port = atoi(argv[++i]);
    else if(strcmp(argv[i], "--strips") == 0)
      g_strips = argv[++i];
    else if(strcmp(argv[i], "--www") == 0)
      g_www = argv[++i];
    else if(strcmp(argv[i], "--archive") == 0)
      g_archive = argv[++i];
    else if(strcmp(argv[i], "--microcode") == 0)
      microcode = argv[++i];
    else if(strcmp(argv[i], "--session-alive-ms") == 0)
      alive_ms = atol(argv[++i]);
    else if(strcmp(argv[i], "--ca-file") == 0)
      g_ca_file = argv[++i];
    else if(strcmp(argv[i], "--target-give-up-ms") == 0)
      give_up_ms = atol(argv[++i]);
    else if(strcmp(argv[i], "--tls-dir") == 0)
      tls_dir = argv[++i];
    else {
      usage();
      return 2;
    }
  }
  if(port < 1 ||
     port > 65535 ||
     alive_ms < 100 ||
     alive_ms > SC_SESSION_ALIVE_MS ||
     give_up_ms < 100 ||
     give_up_ms > 3600000) {
    usage();
    return 2;
  }
  g_target_give_up_ms = (uint32_t)give_up_ms;
  if(microcode) {
    FILE* f = fopen(microcode, "rb");
    if(!f) {
      fprintf(stderr, "ftwebd: no microcode at %s (--microcode)\n", microcode);
      return 1;
    }
    fclose(f);
  }
  if(make_dir(g_strips)) {
    fprintf(stderr, "ftwebd: cannot create %s\n", g_strips);
    return 1;
  }
  if(g_is_tls && (make_dir(tls_dir) != 0 || tls_init(tls_dir) != 0)) {
    fprintf(stderr, "ftwebd: no https (--no-tls for plain http)\n");
    return 1;
  }
  if(block_stop() != 0) {
    fprintf(stderr, "ftwebd: cannot block the stop signals\n");
    return 1;
  }
  load_lens();
#ifndef _WIN32
  /* a client gone mid-answer: send fails instead of killing ftwebd
   * (io_host_init does it too; the fake's does not) */
  signal(SIGPIPE, SIG_IGN);
#endif
  io_host_init();
  if(io_scsi_init(say_start, NULL) != 0) return 1;
  task_init();

  outputs_config outputs;
  outputs.strips = g_strips;
  outputs.archive = g_archive;
  outputs.ledger = "ledger.txt";
  outputs.lens = &g_lens;
  outputs.ca_file = g_ca_file;
  outputs.give_up_ms = g_target_give_up_ms;
  outputs.abort = &g_queue.abort;
  outputs_init(&outputs);
  sc_ledger_init(&g_ledger, outputs_store_ledger, NULL);
  uint32_t ledger_lines;
  if(outputs_load_ledger(&g_ledger, &ledger_lines) != 0) return 1;
  printf("ledger.txt: %" PRIu32 " lines\n", ledger_lines);
  if(focusmap_init(&g_focusmap, "focusmap.txt") != 0) return 1;
  if(target_init("connections.txt", "target.txt", job_busy, g_ca_file) != 0) {
    return 1;
  }

  scanner_config scanner;
  scanner.microcode = microcode;
  scanner.message = outputs_message;
  scanner_init(&scanner);
  if(scanner_open() != 0)
    fprintf(stderr, "ftwebd: no scanner yet; each task tries again\n");

  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &g_lens;
  config.lamp = QUEUE_LAMP;
  config.first_hold_ms = scanner_first_hold_ms();
  config.outputs = outputs_for_queue();
  config.scanner = scanner_for_queue();
  config.ledger = &g_ledger;
  config.now_ms = control_clock;
  config.wall_seconds = control_wall_clock;
  config.message = outputs_message;
#ifdef FTWEBD_FAKE
  /* tests only (never in ftwebd): short archive scans */
  const char* keep = getenv("FTWEBD_FAKE_KEEP_LINES");
  if(keep != NULL) config.keep_lines_max = strtoll(keep, NULL, 10);
#endif
  sc_queue_init(&g_queue, &config);
  sc_data_watch(outputs_data(), control_clock, stop_unread, NULL);
  /* safe: alive_ms was checked to be 100..SC_SESSION_ALIVE_MS */
  control_init(&g_queue, (uint32_t)alive_ms, drop_data);
  if(sc_queue_start(&g_queue) != 0 ||
     control_start() != 0 ||
     sc_thread_start(&g_pump, pump, NULL) != 0 ||
     catch_stop() != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return 1;
  }

#ifdef _WIN32
  if(WSAStartup(MAKEWORD(2, 2), &wsa)) {
    fprintf(stderr, "ftwebd: WSAStartup failed\n");
    return 1;
  }
#endif
  ls = socket(AF_INET, SOCK_STREAM, 0);
  sock_private(ls);
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((unsigned short)port);
  if(bind(ls, (struct sockaddr*)&a, sizeof a) || listen(ls, 16)) {
    fprintf(stderr, "ftwebd: cannot listen on port %d\n", port);
    stop_and_exit();
  }
  printf("ftwebd: %s://<this machine>:%d/  (strips in %s)\n",
         g_is_tls ? "https" : "http", port, g_strips);
  fflush(stdout);
  for(;;) {
    pthread_t th;
    sock_t* c = malloc(sizeof *c);
    if(!c) continue;
    *c = accept_private(ls);
#ifdef _WIN32
    if(*c == INVALID_SOCKET) {
#else
    if(*c < 0) {
#endif
      free(c);
      continue;
    }
    if(pthread_create(&th, NULL, serve, c)) {
      sock_close(*c);
      free(c);
      continue;
    }
    pthread_detach(th);
  }
}
