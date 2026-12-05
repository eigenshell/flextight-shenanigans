/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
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
#include "flash_file.h"
#include "focusmap.h"
#include "ft_dmax_text.h"
#include "ft_focus.h"
#include "ft_focus_io.h"
#include "ft_focus_text.h"
#include "ft_microcode.h"
#include "ft_version.h"
#include "http.h"
#include "io_host.h"
#include "io_scsi.h"
#include "loop.h"
#include "platform.h"
#include "sc_api.h"
#include "sc_body.h"
#include "sc_events.h"
#include "sc_flash.h"
#include "sc_focusmap.h"
#include "sc_http.h"
#include "sc_ledger.h"
#include "sc_microcode.h"
#include "sc_microcode_store.h"
#include "sc_outputs.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "sc_scanner.h"
#include "sc_ws.h"
#include "task.h"
#include "tls.h"
#ifdef FTWEBD_FAKE
#include "setup_fake.h"
#include "update.h"
#endif

#define QUEUE_SCAN_LAMP_LEVEL 255
#define MICROCODE_FLASH_NAME "microcode.flash"
#define OLD_STORED_MICROCODE_NAME FT_MICROCODE_FILE
#define STATE_PATH_CAPACITY_BYTES 600
#define FLASH_SECTOR_BYTES_AS_ON_THE_PICO 4096u
#define FLASH_PAGE_BYTES_AS_ON_THE_PICO 256u
#define MICROCODE_RECORD_COPIES 2u
#define MICROCODE_RECORD_END_BYTES \
  (SC_MICROCODE_STORE_OFFSET +     \
   MICROCODE_RECORD_COPIES * SC_MICROCODE_STORE_COPY_BYTES)
#define MICROCODE_FLASH_BYTES                                              \
  ((MICROCODE_RECORD_END_BYTES + FLASH_SECTOR_BYTES_AS_ON_THE_PICO - 1u) / \
   FLASH_SECTOR_BYTES_AS_ON_THE_PICO *                                     \
   FLASH_SECTOR_BYTES_AS_ON_THE_PICO)
#define READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE (FT_MICROCODE_BYTES + 1)
#define IMPORT_LINE_BYTES (IO_PATH_MAX + SC_MICROCODE_REASON_BYTES + 32)
#define MICROCODE_POST_STORED_STATUS 202

static const char* g_www = "www";
#ifdef FTWEBD_FAKE
static const char* g_state_dir = "state";
#else
static const char* g_state_dir = "/var/lib/ftwebd";
#endif
static ft_lens g_lens;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_queue g_queue;
static sc_events g_events;
static sc_api g_api;
static flash_file g_microcode_flash_file;
static sc_flash g_microcode_flash;
static sc_microcode_config g_microcode;
#ifndef FTWEBD_FAKE
static bool g_is_tls = true;
#else
static bool g_is_tls = false;
#endif

static void keep_socket_from_child_processes(int s) {
  int fl = fcntl(s, F_GETFD);
  if(fl >= 0) fcntl(s, F_SETFD, fl | FD_CLOEXEC);
}

static int make_dir(const char* p) {
  return mkdir(p, 0777) && errno != EEXIST ? -1 : 0;
}

static int split_path_skipping_empty_segments(const char* path, char* copy,
                                              size_t copy_capacity,
                                              char** segments,
                                              int segments_max) {
  int n = 0;
  char* p;
  size_t length = strlen(path);
  if(length >= copy_capacity) return -1;
  memcpy(copy, path, length + 1);
  for(p = copy; *p;) {
    if(*p == '/') {
      *p++ = 0;
      continue;
    }
    if(n == segments_max) return -1;
    segments[n++] = p;
    while(*p && *p != '/') p++;
  }
  return n;
}

#ifdef FTWEBD_FAKE
static void fill_outputs_test_knobs_from_the_environment(
  sc_outputs_test_knobs* knobs) {
  const char* auto_ack = getenv("FTWEBD_FAKE_AUTO_ACK");
  knobs->is_every_record_acked_at_once =
    auto_ack != NULL && strcmp(auto_ack, "1") == 0;
  const char* short_scan = getenv("FTWEBD_FAKE_SHORT_SCAN");
  unsigned long scan_number = 0;
  unsigned long long image_lines = 0;
  if(short_scan != NULL &&
     sscanf(short_scan, "%lu:%llu", &scan_number, &image_lines) == 2) {
    knobs->scan_number_to_cut_short_or_zero = (uint32_t)scan_number;
    knobs->image_lines_kept_in_the_cut_scan = image_lines;
  }
}
#endif

#ifdef FTWEBD_FAKE
static const ft_microcode_entry SYNTHETIC_TEST_IMAGE = {
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4",
  "synthetic (tests only)", "ftio's fake scanner"};

static void know_the_tested_images_and_the_synthetic_one(
  sc_microcode_config* config) {
  uint32_t count = ft_microcode_tested_count + 1;
  ft_microcode_entry* known = malloc(count * sizeof *known);
  if(known == NULL) return;
  memcpy(known, ft_microcode_tested, ft_microcode_tested_count * sizeof *known);
  known[count - 1] = SYNTHETIC_TEST_IMAGE;
  config->known = known;
  config->known_count = count;
}
#endif

static void drop_unsaved_data_when_no_page_is_alive(void* context) {
  (void)context;
  sc_data_drop(sc_outputs_data_ring());
}

static int32_t check_focus_or_dmax_text(void* context, const char* name,
                                        const char* text, size_t n,
                                        char* reason) {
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

static void stop_task_nobody_reads(void* context, uint32_t task) {
  (void)context;
  fprintf(stderr, "ftwebd: task %" PRIu32 ": no reader: it stops\n", task);
  sc_queue_delete(&g_queue, task);
}

static void sync_the_microcode_flash(void) {
  if(flash_file_sync(&g_microcode_flash_file) == 0) return;
  fprintf(stderr, "ftwebd: cannot sync %s/%s\n", g_state_dir,
          MICROCODE_FLASH_NAME);
}

static void route_microcode(sc_api_reply* reply, http_req* r, int get,
                            int post) {
  control_check check = control_touch(r->token);
  if(get) {
    sc_microcode_get(reply);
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
  sc_microcode_post(reply, r->body, r->body_length_bytes,
                    sc_queue_has_job(&g_queue));
  if(reply->head.code == MICROCODE_POST_STORED_STATUS)
    sync_the_microcode_flash();
}

#ifdef FTWEBD_FAKE
static bool is_answered_as_an_update_route(http_req* r, sc_api_reply* reply,
                                           int n, char** seg, bool get,
                                           bool post) {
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

static void redirect_plain_http_to_https(http_req* r, sc_api_reply* reply) {
  char location[sizeof r->host + sizeof r->target + 8];
  if(r->host[0] == 0 || strpbrk(r->host, " \t/\\") != NULL) {
    sc_api_reply_error(reply, 400, "no Host: use https://");
    return;
  }
  snprintf(location, sizeof location, "https://%s%s", r->host, r->target);
  sc_api_reply_redirect(reply, location);
}

static sc_api_route_result route(const sc_conn_request* request_in,
                                 sc_api_reply* reply) {
  http_req request_on_the_stack_off_the_ram_budget;
  http_req* r = &request_on_the_stack_off_the_ram_budget;
  char copy[512], *seg[8];
  http_fill_request(r, request_in->head);
  r->body = request_in->body;
  r->body_length_bytes = request_in->body_length;
  if(request_in->is_plain_http_on_https_port) {
    redirect_plain_http_to_https(r, reply);
    return SC_API_REPLIED;
  }
  int n =
    split_path_skipping_empty_segments(r->path, copy, sizeof copy, seg, 8);
  bool get = strcmp(r->method, "GET") == 0;
  bool post = strcmp(r->method, "POST") == 0;

#ifdef FTWEBD_FAKE
  if(setup_fake_route(r, reply)) return SC_API_REPLIED;
  if(is_answered_as_an_update_route(r, reply, n, seg, get, post))
    return SC_API_REPLIED;
#endif
  if(n == 2 &&
     strcmp(seg[0], "setup") == 0 &&
     strcmp(seg[1], "microcode") == 0) {
    route_microcode(reply, r, get, post);
    return SC_API_REPLIED;
  }
  sc_api_request request = {
    r->method,       r->path,          r->query,
    r->token,        r->if_none_match, r->last_event_id,
    r->is_websocket, r->body,          r->body_length_bytes};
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

static void say_scsi_start_message(void* context, const char* text) {
  (void)context;
  fprintf(stderr, "ftwebd: %s", text);
}

static bool has_a_task_newer_than(uint32_t* newest_id) {
  sc_task_status task;
  bool has_newer = false;
  while(sc_queue_status_after(&g_queue, *newest_id, &task, NULL)) {
    *newest_id = task.id;
    has_newer = true;
  }
  return has_newer;
}

static void pump_queue_events_and_flush_focusmap_at_job_end(void) {
  static uint64_t seen;
  static uint32_t newest_id;
  static bool has_pumped, had_job;
  sc_queue_status status;
  sc_queue_status_after(&g_queue, UINT32_MAX, NULL, &status);
  if(has_pumped == false || status.revision != seen) {
    sc_events_queue(&g_events);
    seen = status.revision;
    has_pumped = true;
  }
  if(has_a_task_newer_than(&newest_id)) had_job = true;
  bool has_job = sc_queue_has_job(&g_queue);
  bool is_job_end = had_job && !has_job;
  if(is_job_end) focusmap_flush(&g_focusmap);
  had_job = has_job;
}

static uint32_t tick(void) {
  control_tick();
  pump_queue_events_and_flush_focusmap_at_job_end();
#ifdef FTWEBD_FAKE
  return update_step_then_ms_until_next(control_now_ms());
#else
  return LOOP_NO_TICK_DUE;
#endif
}

static void open_the_microcode_flash(void) {
  char path[STATE_PATH_CAPACITY_BYTES];
  int written =
    snprintf(path, sizeof path, "%s/%s", g_state_dir, MICROCODE_FLASH_NAME);
  bool is_path_whole = written >= 0 && (size_t)written < sizeof path;
  if(is_path_whole &&
     flash_file_open(&g_microcode_flash_file, path, MICROCODE_FLASH_BYTES,
                     FLASH_SECTOR_BYTES_AS_ON_THE_PICO,
                     FLASH_PAGE_BYTES_AS_ON_THE_PICO, &g_microcode_flash) == 0)
    return;
  memset(&g_microcode_flash, 0, sizeof g_microcode_flash);
  g_microcode_flash_file.descriptor_or_minus_one_when_closed = -1;
  fprintf(stderr, "ftwebd: cannot open %s/%s: no microcode store\n",
          g_state_dir, MICROCODE_FLASH_NAME);
}

static void log_import(const char* path, const char* reason_or_null) {
  const sc_platform* platform = platform_posix(g_www);
  char line[IMPORT_LINE_BYTES];
  if(reason_or_null == NULL) {
    snprintf(line, sizeof line, "microcode: imported %s", path);
  } else {
    snprintf(line, sizeof line, "%s: not imported: %s", path, reason_or_null);
  }
  platform->log(platform->context, line);
}

static void import_read_image(const char* path, const uint8_t* image,
                              size_t length_bytes) {
  char reason[SC_MICROCODE_REASON_BYTES];
  if(sc_microcode_import_if_none_stored(image, length_bytes, reason) != 0) {
    log_import(path, reason);
    return;
  }
  sync_the_microcode_flash();
  log_import(path, NULL);
}

static void import_microcode_file_if_none_stored(const char* path) {
  if(sc_microcode_is_stored()) return;
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    if(errno != ENOENT) log_import(path, strerror(errno));
    return;
  }
  uint8_t* image = malloc(READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE);
  if(image == NULL) {
    fclose(file);
    log_import(path, "out of memory");
    return;
  }
  size_t length = fread(image, 1, READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE, file);
  bool is_read = ferror(file) == 0;
  fclose(file);
  if(is_read) {
    import_read_image(path, image, length);
  } else {
    log_import(path, "a read error");
  }
  free(image);
}

static void import_the_old_stored_file_then_the_given_one(
  const char* microcode_or_null) {
  char old_stored[STATE_PATH_CAPACITY_BYTES];
  int written = snprintf(old_stored, sizeof old_stored, "%s/%s", g_state_dir,
                         OLD_STORED_MICROCODE_NAME);
  if(written >= 0 && (size_t)written < sizeof old_stored)
    import_microcode_file_if_none_stored(old_stored);
  if(microcode_or_null != NULL)
    import_microcode_file_if_none_stored(microcode_or_null);
}

static void start_microcode(const char* microcode_or_null) {
  open_the_microcode_flash();
  memset(&g_microcode, 0, sizeof g_microcode);
  g_microcode.data = &g_microcode_flash;
  g_microcode.data_mapped_or_null = NULL;
  g_microcode.known = ft_microcode_tested;
  g_microcode.known_count = ft_microcode_tested_count;
#ifdef FTWEBD_FAKE
  know_the_tested_images_and_the_synthetic_one(&g_microcode);
#endif
  g_microcode.queue = &g_queue;
  g_microcode.events = &g_events;
  g_microcode.platform = platform_posix(g_www);
  sc_microcode_init(&g_microcode);
  import_the_old_stored_file_then_the_given_one(microcode_or_null);
}

typedef struct stop_signals {
  sigset_t blocked;
} stop_signals;

typedef struct running_ftwebd {
  stop_signals signals;
  sc_queue* queue;
  sc_focusmap* focusmap;
  sc_events* events;
} running_ftwebd;

typedef struct ftwebd_options {
  const char* microcode_or_null;
  const char* tls_dir;
  uint32_t alive_ms;
  uint32_t ping_ms;
  const char* setup_flash_or_null;
  const char* update_dir_or_null;
} ftwebd_options;

static void stop_and_exit(const running_ftwebd* running) {
  fprintf(stderr, "ftwebd: stopping\n");
  int32_t parked = sc_queue_stop(running->queue);
  focusmap_flush(running->focusmap);
  sc_events_stop(running->events);
  sc_scanner_close();
  fprintf(stderr, "ftwebd: stopped%s\n",
          parked == 0 ? "" : " (the park failed)");
  fflush(stdout);
  fflush(stderr);
  exit(parked == 0 ? 0 : 1);
}

static void* wait_for_stop(void* argument) {
  const running_ftwebd* running = argument;
  int signal_number;
  while(sigwait(&running->signals.blocked, &signal_number) != 0) {
  }
  stop_and_exit(running);
  return NULL;
}

static int32_t block_stop_signals(stop_signals* signals) {
  sigemptyset(&signals->blocked);
  sigaddset(&signals->blocked, SIGINT);
  sigaddset(&signals->blocked, SIGTERM);
  return pthread_sigmask(SIG_BLOCK, &signals->blocked, NULL) != 0 ? -1 : 0;
}

static int32_t catch_stop(running_ftwebd* running) {
  pthread_t thread;
  if(pthread_create(&thread, NULL, wait_for_stop, running) != 0) return -1;
  pthread_detach(thread);
  return 0;
}

static int32_t start_modules(const ftwebd_options* options) {
#ifdef FTWEBD_FAKE
  if(setup_fake_init(options->setup_flash_or_null) != 0) {
    fprintf(stderr, "ftwebd_fake: cannot open the setup flash file\n");
    return -1;
  }
#endif
  if(g_is_tls && (make_dir(options->tls_dir) != 0 ||
                  tls_init_key_and_certificate(options->tls_dir) != 0)) {
    fprintf(stderr, "ftwebd: no https (--no-tls for plain http)\n");
    return -1;
  }
  if(sc_ws_init_crypto() != 0) {
    fprintf(stderr, "ftwebd: crypto init failed (the data socket)\n");
    return -1;
  }
  load_lens();
  io_host_init();
  if(io_scsi_init(say_scsi_start_message, NULL) != 0) return -1;
  uint32_t random_run_id_for_the_page = 0;
  if(psa_generate_random((uint8_t*)&random_run_id_for_the_page,
                         sizeof random_run_id_for_the_page) != PSA_SUCCESS) {
    fprintf(stderr, "ftwebd: no random boot id\n");
    return -1;
  }
  sc_events_init(&g_events, random_run_id_for_the_page);
  if(loop_init() != 0) {
    fprintf(stderr, "ftwebd: no wake pipe\n");
    return -1;
  }
  sc_events_set_wake(&g_events, loop_wake_hook, NULL);

  sc_outputs_config outputs;
  outputs.running_scan_abort_flag = &g_queue.abort;
  outputs.progress_line_events = &g_events;
  outputs.is_scan_failed_once_the_page_keeps_the_scanner_waiting = false;
  outputs.platform = platform_posix(g_www);
  memset(&outputs.test_knobs, 0, sizeof outputs.test_knobs);
#ifdef FTWEBD_FAKE
  fill_outputs_test_knobs_from_the_environment(&outputs.test_knobs);
#endif
  sc_outputs_init(&outputs);
  sc_data_set_wake(sc_outputs_data_ring(), loop_wake_hook, NULL);
  sc_ledger_init(&g_ledger, random_run_id_for_the_page);
  if(focusmap_init(&g_focusmap, "focusmap.txt") != 0) return -1;
  if(make_dir(g_state_dir) != 0) {
    fprintf(stderr, "ftwebd: cannot create %s (--state-dir)\n", g_state_dir);
    return -1;
  }
  start_microcode(options->microcode_or_null);

  static sc_scanner_config scanner;
  memset(&scanner, 0, sizeof scanner);
  scanner.message = sc_outputs_message_target();
  scanner.image = sc_microcode_image();
  scanner.watcher = sc_microcode_watcher();
  sc_scanner_init(&scanner);

  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &g_lens;
  config.lamp = QUEUE_SCAN_LAMP_LEVEL;
  config.first_hold_ms = SC_SCANNER_WARM_LAMP_FIRST_HOLD_MS;
  config.outputs = sc_outputs_for_queue();
  config.scanner = sc_scanner_for_queue();
  config.ledger = &g_ledger;
  config.monotonic_ms_or_null = control_clock;
  config.message = sc_outputs_message_target();
  config.changed = loop_wake_hook;
  sc_queue_init(&g_queue, &config);
  if(sc_scanner_post_first_open(&g_queue) == false)
    fprintf(stderr, "ftwebd: cannot post the scanner's first open\n");
  sc_data_watch(sc_outputs_data_ring(), control_clock, stop_task_nobody_reads,
                NULL);
#ifdef FTWEBD_FAKE
  if(options->update_dir_or_null != NULL &&
     update_init(options->update_dir_or_null, &g_queue, &g_events) != 0)
    return -1;
#endif
  sc_api_config api;
  memset(&api, 0, sizeof api);
  api.queue = &g_queue;
  api.ledger = &g_ledger;
  api.focusmap = &g_focusmap;
  api.events = &g_events;
  api.platform = platform_posix(g_www);
  api.controller_alive_ms = options->alive_ms;
  api.version = FT_VERSION;
  api.check_file = check_focus_or_dmax_text;
  api.data_ring = sc_outputs_data_ring();
  api.data_socket_ping_ms = options->ping_ms;
  api.on_no_page_alive_or_null = drop_unsaved_data_when_no_page_is_alive;
  sc_api_init(&g_api, &api);
  control_init(&g_api);
  return 0;
}

static int32_t start_ftwebd(const ftwebd_options* options,
                            running_ftwebd* running) {
  if(block_stop_signals(&running->signals) != 0) {
    fprintf(stderr, "ftwebd: cannot block the stop signals\n");
    return -1;
  }
  if(start_modules(options) != 0) return -1;
  if(sc_queue_start(&g_queue) != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
  running->queue = &g_queue;
  running->focusmap = &g_focusmap;
  running->events = &g_events;
  if(catch_stop(running) != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
  return 0;
}

int main(int argc, char** argv) {
  const char* microcode = NULL;
  const char* tls_dir = ".";
  struct sockaddr_in a;
  socklen_t bound_length;
  int ls;
  int i, port = 8080, one = 1;
  long alive_ms = SC_SESSION_ALIVE_MS;
  long ping_ms = SC_API_SOCKET_PING_MS;
#ifdef FTWEBD_FAKE
  const char* setup_flash = NULL;
  const char* update_dir_or_null = NULL;
#endif

  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ftwebd %s\n", FT_VERSION);
    return 0;
  }
  for(i = 1; i < argc; i++) {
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
      update_dir_or_null = argv[++i];
#endif
    else {
      usage();
      return 2;
    }
  }
  if(port < 0 ||
     port > 65535 ||
     alive_ms < 100 ||
     alive_ms > SC_SESSION_ALIVE_MS ||
     ping_ms < 100 ||
     ping_ms > 60000) {
    usage();
    return 2;
  }
  uint32_t checked_alive_ms = (uint32_t)alive_ms;
  uint32_t checked_ping_ms = (uint32_t)ping_ms;
  if(microcode) {
    FILE* f = fopen(microcode, "rb");
    if(!f) {
      fprintf(stderr, "ftwebd: no microcode at %s (--microcode)\n", microcode);
      return 1;
    }
    fclose(f);
  }
  ftwebd_options options;
  memset(&options, 0, sizeof options);
  options.microcode_or_null = microcode;
  options.tls_dir = tls_dir;
  options.alive_ms = checked_alive_ms;
  options.ping_ms = checked_ping_ms;
#ifdef FTWEBD_FAKE
  options.setup_flash_or_null = setup_flash;
  options.update_dir_or_null = update_dir_or_null;
#endif
  running_ftwebd running;
  if(start_ftwebd(&options, &running) != 0) return 1;

  ls = socket(AF_INET, SOCK_STREAM, 0);
  keep_socket_from_child_processes(ls);
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((unsigned short)port);
  bound_length = sizeof a;
  if(bind(ls, (struct sockaddr*)&a, sizeof a) ||
     listen(ls, 16) ||
     getsockname(ls, (struct sockaddr*)&a, &bound_length)) {
    fprintf(stderr, "ftwebd: cannot listen on port %d\n", port);
    stop_and_exit(&running);
  }
  fcntl(ls, F_SETFL, fcntl(ls, F_GETFL) | O_NONBLOCK);
  printf("ftwebd: %s://<this machine>:%d/\n", g_is_tls ? "https" : "http",
         ntohs(a.sin_port));
  fflush(stdout);
  loop_config loop = {ls, g_is_tls, &g_api, route, tick};
  loop_run(&loop);
  return 0;
}
