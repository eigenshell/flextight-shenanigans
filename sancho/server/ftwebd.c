/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftwebd: Sancho's web server. Owns the scanner (libsancho in-process:
 * the task queue, its 4-task ledger and the session lock), serves the
 * page, takes the page's tasks as JSON and streams what happens (SSE)
 * and each scan's data (the data ring: sc_data.h). Sancho stores no
 * user data: the page keeps every scan in its library. LAN only; one
 * controlling page at a time (the session token is a lock, not
 * security). The server does no image or planning work: the page does
 * (ftweb.wasm); here the scanner's own files (focus.txt, dmax.txt, the
 * focus map) are only checked before they are kept.
 *
 *   ftwebd [--port 8080] [--www www]
 *          [--microcode file] [--session-alive-ms 30000]
 *          [--tls-dir .] [--no-tls] [--socket-ping-ms 15000]
 *          [--state-dir /var/lib/ftwebd]
 *
 * --state-dir: Sancho's device state, made when missing: the microcode
 * image a page handed over (microcode.h; ftwebd_fake's default: state in
 * the current directory). When the scanner answers as its loader (after
 * a power-up) that image is uploaded; without one, --microcode's
 * MICROCOD.3XX, else one beside ftwebd, then in the current
 * directory. --session-alive-ms: how long a
 * controller with no event stream and no request stays alive (tests
 * shorten it). --socket-ping-ms: how often the data socket pings (dead
 * after twice that without a frame; tests shorten it). Run it from its
 * folder: focus.txt (the lens model, read once at start), dmax.txt (the
 * page's measured Dmax) and focusmap.txt are there. https on
 * --port (tls.h: the key and self-signed certificate made in --tls-dir;
 * plain http there is answered with a 301 to https); --no-tls: plain
 * http only, as before. ftwebd_fake is plain unless
 * given --tls (the tests speak http). ftwebd_fake also serves the
 * Wi-Fi setup portal (setup_fake.h: /setup, /setup/scan, /setup/join,
 * /setup/status, /setup/done) on a scripted radio, its data partition
 * in --setup-flash FILE (default: a temporary file); ftwebd never does
 * (the portal is the Pico's). ftwebd_fake --update-dir DIR also serves
 * Sancho's own update from DIR (update.h: GET /api/update, POST
 * /api/update/install and /api/update/channel); ftwebd has none.
 *
 * The routes: sancho/server/README.md (API).
 *
 * Every file written goes to <file>.tmp and is renamed over it: a GET
 * racing a write gets the old file or the new one. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* accept4 */
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <psa/crypto.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "control.h"
#include "focusmap.h"
#include "ft_dmax_text.h"
#include "ft_focus.h"
#include "ft_focus_io.h"
#include "ft_focus_text.h"
#include "ft_version.h"
#include "http.h"
#include "io_host.h"
#include "io_scsi.h"
#include "loop.h"
#include "microcode.h"
#include "outputs.h"
#include "platform.h"
#include "sc_api.h"
#include "sc_body.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_http.h"
#include "sc_ledger.h"
#include "sc_queue.h"
#include "sc_ws.h"
#include "scanner.h"
#include "task.h"
#include "tls.h"
#ifdef FTWEBD_FAKE
#include "setup_fake.h"
#include "update.h"
#endif

/* the lamp every queue scan uses (ft's jobs) */
#define QUEUE_LAMP 255

static const char* g_www = "www";
/* --state-dir: the device state (the stored microcode). The fake keeps
 * it in its run folder: the tests run it in a fresh one each. */
#ifdef FTWEBD_FAKE
static const char* g_state_dir = "state";
#else
static const char* g_state_dir = "/var/lib/ftwebd";
#endif
static ft_lens g_lens;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_queue g_queue;
/* the event stream's events (sc_events.h) */
static sc_events g_events;
/* Sancho's API (sc_api.h), behind control.c's lock */
static sc_api g_api;
/* https on the port (--no-tls: plain). The fake is plain unless
 * --tls. */
#ifndef FTWEBD_FAKE
static bool g_is_tls = true;
#else
static bool g_is_tls = false;
#endif

/* s kept from any child process the platform might start */
static void sock_private(int s) {
  int fl = fcntl(s, F_GETFD);
  if(fl >= 0) fcntl(s, F_SETFD, fl | FD_CLOEXEC);
}

static int make_dir(const char* p) {
  return mkdir(p, 0777) && errno != EEXIST ? -1 : 0;
}

/* path split on '/' (empty segments skipped): seg[0..n) point into a
 * copy; -1 past max */
static int split(const char* path, char* copy, size_t cap, char** seg,
                 int max) {
  int n = 0;
  char* p;
  size_t length = strlen(path);
  if(length >= cap) return -1;
  memcpy(copy, path, length + 1);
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

/* the watchdog: no page alive, the ring's unsaved data goes */
static void drop_data(void* context) {
  (void)context;
  sc_data_drop(outputs_data());
}

/* focus.txt and dmax.txt checked by libft's parsers before a PUT is kept
 * (sc_api's check_file) */
static int32_t check_file(void* context, const char* name, const char* text,
                          size_t n, char* reason) {
  ft_err error;
  int32_t result;
  (void)context;
  if(strcmp(name, "focus.txt") == 0) {
    ft_lens lens;
    result = ft_parse_lens(&lens, text, n, &error);
  } else {
    ft_dmax_table table;
    result = ft_parse_dmax_table(&table, text, n, &error);
  }
  if(result != 0) snprintf(reason, SC_API_REASON_MAX, "%s", error.message);
  return result != 0 ? -1 : 0;
}

/* sc_data: a push nobody read for SC_DATA_READER_TIMEOUT_MS; the task
 * stops as the page's Stop would (DELETE /api/tasks/{id}) */
static void stop_unread(void* context, uint32_t task) {
  (void)context;
  fprintf(stderr, "ftwebd: task %" PRIu32 ": no reader: it stops\n", task);
  sc_queue_delete(&g_queue, task);
}

/* /setup/microcode: GET a viewer's, POST the controller's, refused
 * during a job (microcode.h) */
static void route_microcode(sc_api_reply* reply, http_req* r, int get,
                            int post) {
  control_check check = control_touch(r->token);
  if(get) {
    microcode_get(reply);
    return;
  }
  if(post == false) {
    sc_api_reply_error(reply, 405, "GET or POST only");
    return;
  }
  switch(check) {
    case CONTROL_OK:
      break;
    case CONTROL_NO_TOKEN:
      sc_api_reply_error(reply, 401, "no token: claim the session first");
      return;
    case CONTROL_WRONG_TOKEN:
      sc_api_reply_error(reply, 403, "not the controller");
      return;
  }
  microcode_post(reply, r->body, r->nbody, sc_queue_has_job(&g_queue));
}

#ifdef FTWEBD_FAKE
/* the fake's update (update.h): GET /api/update a viewer's, the rest the
 * controller's; and its version once an installed update restarted it.
 * true: answered */
static bool route_update(http_req* r, sc_api_reply* reply, int n, char** seg,
                         bool get, bool post) {
  if(update_is_on() == false || n < 2 || strcmp(seg[0], "api") != 0)
    return false;
  if(n == 2 && strcmp(seg[1], "status") == 0 && get) {
    char version[SC_UPDATE_VERSION_MAX];
    control_touch(r->token);
    update_current_version(version, sizeof version);
    sc_api_reply_json(reply, 200, "{\"version\":\"%s\"}", version);
    return true;
  }
  if(strcmp(seg[1], "update") != 0) return false;
  control_check check = control_touch(r->token);
  if(!(n == 2 && get)) {
    switch(check) {
      case CONTROL_OK:
        break;
      case CONTROL_NO_TOKEN:
        sc_api_reply_error(reply, 401, "no token: claim the session first");
        return true;
      case CONTROL_WRONG_TOKEN:
        sc_api_reply_error(reply, 403, "not the controller");
        return true;
    }
  }
  update_route(reply, r, n, seg, get, post);
  return true;
}
#endif

/* plain http on the https port: the same URL as https (Host as the
 * browser sent it, with the port) */
static void redirect_https(http_req* r, sc_api_reply* reply) {
  char location[sizeof r->host + sizeof r->target + 8];
  if(r->host[0] == 0 || strpbrk(r->host, " \t/\\") != NULL) {
    sc_api_reply_error(reply, 400, "no Host: use https://");
    return;
  }
  snprintf(location, sizeof location, "https://%s%s", r->host, r->target);
  sc_api_reply_redirect(reply, location);
}

/* The request's reply (the loop's route): plain http on the https port
 * redirected; ftwebd's own routes (the microcode's; the fake's portal
 * and update); else Sancho's API, which may hand a stream back to the
 * loop. The request's view is on the stack (5.5 KB: static, it would
 * count against the RAM budget). */
static sc_api_route_result route(const sc_conn_request* request_in,
                                 sc_api_reply* reply) {
  http_req req;
  http_req* r = &req;
  char copy[512], *seg[8];
  http_fill_request(r, request_in->head);
  r->body = request_in->body;
  r->nbody = request_in->body_length;
  if(request_in->is_plain_on_tls) {
    redirect_https(r, reply);
    return SC_API_REPLIED;
  }
  int n = split(r->path, copy, sizeof copy, seg, 8);
  bool get = strcmp(r->method, "GET") == 0;
  bool post = strcmp(r->method, "POST") == 0;

#ifdef FTWEBD_FAKE
  /* the Wi-Fi setup portal: the fake's only (setup_fake.h) */
  if(setup_fake_route(r, reply)) return SC_API_REPLIED;
  if(route_update(r, reply, n, seg, get, post)) return SC_API_REPLIED;
#endif
  if(n == 2 &&
     strcmp(seg[0], "setup") == 0 &&
     strcmp(seg[1], "microcode") == 0) {
    route_microcode(reply, r, get, post);
    return SC_API_REPLIED;
  }
  sc_api_request request = {r->method,       r->path,          r->query,
                            r->token,        r->if_none_match, r->last_event_id,
                            r->is_websocket, r->body,          r->nbody};
  return control_route(&request, reply);
}

static void usage(void) {
  fprintf(stderr,
          "usage: ftwebd [--port 8080] [--www www]\n"
          "              [--microcode file]"
          " [--session-alive-ms 30000]\n"
          "              [--tls-dir .] [--no-tls] [--socket-ping-ms 15000]\n"
          "              [--state-dir /var/lib/ftwebd]\n"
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

/* The pump, a step of the loop's tick (the queue's changes wake the
 * loop): every change of the queue as a "queue" event; the focus map
 * stored at each job's end. */
static void pump(void) {
  static uint64_t seen;
  static uint32_t newest_id;
  static bool has_pumped, had_job;
  sc_task_status task;
  sc_queue_status status;
  sc_queue_status_after(&g_queue, UINT32_MAX, NULL, &status);
  if(has_pumped == false || status.revision != seen) {
    sc_events_queue(&g_events);
    seen = status.revision;
    has_pumped = true;
  }
  /* a task newer than any seen is a job, even one that came and went
   * between two looks */
  while(sc_queue_status_after(&g_queue, newest_id, &task, NULL)) {
    newest_id = task.id;
    had_job = true;
  }
  /* the job's end (the queue empty again): the focus map stored once
   * (spec 8; a failed store stays dirty, tried at the next end) */
  bool has_job = sc_queue_has_job(&g_queue);
  if(had_job && !has_job) sc_focusmap_flush(&g_focusmap);
  had_job = has_job;
}

/* the loop's timers: the watchdog, the pump */
static void tick(void) {
  control_tick();
  pump();
}

/* Stops cleanly: the watchdog, then the queue (a running scan aborted,
 * the scanner parked), then the streams; exits 0, or 1 when the park
 * failed. */
static void stop_and_exit(void) {
  fprintf(stderr, "ftwebd: stopping\n");
  int32_t parked = sc_queue_stop(&g_queue);
  sc_focusmap_flush(&g_focusmap);
  sc_events_stop(&g_events);
  scanner_close();
  fprintf(stderr, "ftwebd: stopped%s\n",
          parked == 0 ? "" : " (the park failed)");
  fflush(stdout);
  fflush(stderr);
  exit(parked == 0 ? 0 : 1);
}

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

int main(int argc, char** argv) {
  const char* microcode = NULL;
  const char* tls_dir = ".";
  struct sockaddr_in a;
  int ls;
  int i, port = 8080, one = 1;
  long alive_ms = SC_SESSION_ALIVE_MS;
  long ping_ms = SC_API_SOCKET_PING_MS;
#ifdef FTWEBD_FAKE
  const char* setup_flash = NULL;
  /* --update-dir: the update's folder (update.h); none: no update */
  const char* update_dir = NULL;
#endif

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
#ifdef FTWEBD_FAKE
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
    else if(strcmp(argv[i], "--www") == 0)
      g_www = argv[++i];
    else if(strcmp(argv[i], "--microcode") == 0)
      microcode = argv[++i];
    else if(strcmp(argv[i], "--session-alive-ms") == 0)
      alive_ms = atol(argv[++i]);
    else if(strcmp(argv[i], "--tls-dir") == 0)
      tls_dir = argv[++i];
    else if(strcmp(argv[i], "--socket-ping-ms") == 0)
      ping_ms = atol(argv[++i]);
    else if(strcmp(argv[i], "--state-dir") == 0)
      g_state_dir = argv[++i];
#ifdef FTWEBD_FAKE
    else if(strcmp(argv[i], "--setup-flash") == 0)
      setup_flash = argv[++i];
    else if(strcmp(argv[i], "--update-dir") == 0)
      update_dir = argv[++i];
#endif
    else {
      usage();
      return 2;
    }
  }
  if(port < 1 ||
     port > 65535 ||
     alive_ms < 100 ||
     alive_ms > SC_SESSION_ALIVE_MS ||
     ping_ms < 100 ||
     ping_ms > 60000) {
    usage();
    return 2;
  }
  if(microcode) {
    FILE* f = fopen(microcode, "rb");
    if(!f) {
      fprintf(stderr, "ftwebd: no microcode at %s (--microcode)\n", microcode);
      return 1;
    }
    fclose(f);
  }
#ifdef FTWEBD_FAKE
  if(setup_fake_init(setup_flash) != 0) {
    fprintf(stderr, "ftwebd_fake: cannot open the setup flash file\n");
    return 1;
  }
#endif
  if(g_is_tls && (make_dir(tls_dir) != 0 || tls_init(tls_dir) != 0)) {
    fprintf(stderr, "ftwebd: no https (--no-tls for plain http)\n");
    return 1;
  }
  if(block_stop() != 0) {
    fprintf(stderr, "ftwebd: cannot block the stop signals\n");
    return 1;
  }
  if(sc_ws_init() != 0) {
    fprintf(stderr, "ftwebd: crypto init failed (the data socket)\n");
    return 1;
  }
  load_lens();
  /* a client gone mid-answer: send fails instead of killing ftwebd
   * (io_host_init does it too; the fake's does not) */
  signal(SIGPIPE, SIG_IGN);
  io_host_init();
  if(io_scsi_init(say_start, NULL) != 0) return 1;
  /* this run's id, random (PSA, ready since sc_ws_init): the page tells a
   * new run's events from an earlier run's by it */
  uint32_t boot = 0;
  if(psa_generate_random((uint8_t*)&boot, sizeof boot) != PSA_SUCCESS) {
    fprintf(stderr, "ftwebd: no random boot id\n");
    return 1;
  }
  sc_events_init(&g_events, boot);
  /* the executor's events, records and the queue's changes wake the
   * loop */
  if(loop_init() != 0) {
    fprintf(stderr, "ftwebd: no wake pipe\n");
    return 1;
  }
  sc_events_set_wake(&g_events, loop_wake_hook, NULL);

  outputs_config outputs;
  outputs.abort = &g_queue.abort;
  outputs.events = &g_events;
  outputs_init(&outputs);
  sc_data_set_wake(outputs_data(), loop_wake_hook, NULL);
  sc_ledger_init(&g_ledger, boot);
  if(focusmap_init(&g_focusmap, "focusmap.txt") != 0) return 1;
  /* before the scanner opens: a loader gets the stored image */
  if(make_dir(g_state_dir) != 0) {
    fprintf(stderr, "ftwebd: cannot create %s (--state-dir)\n", g_state_dir);
    return 1;
  }
  if(microcode_init(g_state_dir, scanner_bring_up, &g_queue, &g_events) != 0)
    return 1;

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
  config.message = outputs_message;
  config.changed = loop_wake_hook;
  sc_queue_init(&g_queue, &config);
  sc_data_watch(outputs_data(), control_clock, stop_unread, NULL);
#ifdef FTWEBD_FAKE
  if(update_dir != NULL && update_init(update_dir, &g_queue, &g_events) != 0)
    return 1;
#endif
  sc_api_config api;
  memset(&api, 0, sizeof api);
  api.queue = &g_queue;
  api.ledger = &g_ledger;
  api.focusmap = &g_focusmap;
  api.events = &g_events;
  api.platform = platform_posix(g_www);
  /* safe: alive_ms was checked to be 100..SC_SESSION_ALIVE_MS */
  api.alive_ms = (uint32_t)alive_ms;
  api.version = FT_VERSION;
  api.check_file = check_file;
  api.data = outputs_data();
  /* safe: ping_ms was checked to be 100..60000 */
  api.ping_ms = (uint32_t)ping_ms;
  api.gone = drop_data;
  sc_api_init(&g_api, &api);
  control_init(&g_api);
  if(sc_queue_start(&g_queue) != 0 || catch_stop() != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return 1;
  }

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
  fcntl(ls, F_SETFL, fcntl(ls, F_GETFL) | O_NONBLOCK);
  printf("ftwebd: %s://<this machine>:%d/\n", g_is_tls ? "https" : "http",
         port);
  fflush(stdout);
  loop_config loop = {ls, g_is_tls, &g_api, route, tick};
  loop_run(&loop);
  return 0;
}
