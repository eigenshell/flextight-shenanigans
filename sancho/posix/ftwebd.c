/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <mbedtls/platform_util.h>
#include <netinet/in.h>
#include <poll.h>
#include <psa/crypto.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "addresses.h"
#include "control.h"
#include "flash_file.h"
#include "ft_microcode.h"
#include "ft_version.h"
#include "io_host.h"
#include "io_scsi.h"
#include "net_posix.h"
#include "platform.h"
#include "sc_api.h"
#include "sc_app.h"
#include "sc_flash.h"
#include "sc_microcode.h"
#include "sc_microcode_store.h"
#include "sc_server.h"
#include "sc_tls.h"
#include "sc_ws.h"
#ifdef FTWEBD_FAKE
#include "fake_update.h"
#include "http.h"
#include "sc_fake_portal.h"
#endif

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
#define NO_FALLBACK_HOST_ON_A_MACHINE_OF_MANY_ADDRESSES ""
#define OLD_KEY_FILE "sancho.key"
#define OLD_CERTIFICATE_FILE "sancho.crt"
#define OLD_PEM_BYTES_AT_MOST 65536
#define SECONDS_PER_DAY 86400
#define CONNECTION_SLOTS 64
#define CONNECTIONS_WAITING_MAX 64
#define CONNECTION_IN_BYTES 2048
#define CONNECTION_OUT_BYTES 16384
#define LISTEN_AND_WAKE_FDS 2
#define WAKE_FD_INDEX 1
#define NO_TICK_DUE UINT32_MAX
#ifdef FTWEBD_FAKE
#define NAMES_FILE_LINE_BYTES 128
#endif

typedef char a_connection_holds_a_whole_pull_of_the_app
  [CONNECTION_OUT_BYTES >= SC_APP_CONNECTION_OUT_BYTES_MIN ? 1 : -1];
#ifdef FTWEBD_FAKE
typedef char the_fake_portals_lent_reply_leaves_whole_before_the_next_request
  [CONNECTION_OUT_BYTES >= SC_FAKE_PORTAL_CONNECTION_OUT_BYTES_MIN ? 1 : -1];
#endif

static const char* g_www = "www";
#ifdef FTWEBD_FAKE
static const char* g_state_dir = "state";
#else
static const char* g_state_dir = "/var/lib/ftwebd";
#endif
static flash_file g_microcode_flash_file;
static sc_flash g_microcode_flash;
static const char* g_microcode_to_import_or_null;
static sc_app_config g_app;
static bool g_has_said_the_microcode_sync_failed;
#ifndef FTWEBD_FAKE
static bool g_is_tls = true;
#else
static bool g_is_tls = false;
#endif
static net_posix g_net_posix;
static sc_net g_net;
static sc_server_config g_server_config;
static sc_server g_server;

typedef char
  a_look_fits_a_poll_timeout[SC_SERVER_IDLE_LOOK_MS <= INT32_MAX ? 1 : -1];

typedef struct polled_fds {
  struct pollfd fds[LISTEN_AND_WAKE_FDS + CONNECTION_SLOTS];
  nfds_t count;
} polled_fds;

static void keep_socket_from_child_processes(int s) {
  int fl = fcntl(s, F_GETFD);
  if(fl >= 0) fcntl(s, F_SETFD, fl | FD_CLOEXEC);
}

static int make_dir(const char* p) {
  return mkdir(p, 0777) && errno != EEXIST ? -1 : 0;
}

#ifdef FTWEBD_FAKE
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

static const ft_microcode_entry SYNTHETIC_TEST_IMAGE = {
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4",
  "synthetic (tests only)", "ftio's fake scanner"};

static void know_the_tested_images_and_the_synthetic_one(
  sc_app_config* config) {
  uint32_t count = ft_microcode_tested_count + 1;
  ft_microcode_entry* known = malloc(count * sizeof *known);
  if(known == NULL) return;
  memcpy(known, ft_microcode_tested, ft_microcode_tested_count * sizeof *known);
  known[count - 1] = SYNTHETIC_TEST_IMAGE;
  config->known_microcode = known;
  config->known_microcode_count = count;
}

static bool is_answered_as_an_update_route(http_req* r, sc_api_reply* reply,
                                           int n, char** seg, bool get,
                                           bool post) {
  if(update_is_on() == false || n < 2 || strcmp(seg[0], "api") != 0)
    return false;
  if(n == 2 && strcmp(seg[1], "status") == 0 && get) {
    char version[SC_UPDATE_VERSION_MAX];
    sc_app_touch(r->token);
    update_current_version(version, sizeof version);
    sc_api_reply_json(reply, 200, "{\"version\":\"%s\"}", version);
    return true;
  }
  if(strcmp(seg[1], "update") != 0) return false;
  sc_api_check check = sc_app_touch(r->token);
  if(!(n == 2 && get)) {
    switch(check) {
      case SC_API_CONTROLLER:
        break;
      case SC_API_NO_TOKEN:
        sc_api_reply_error(reply, 401, "no token: claim the session first");
        return true;
      case SC_API_WRONG_TOKEN:
        sc_api_reply_error(reply, 403, "not the controller");
        return true;
    }
  }
  update_route(reply, r, n, seg, get, post);
  return true;
}

static flash_file g_setup_flash_file;
static sc_flash g_setup_flash;
static sc_fake_portal_config g_fake_portal;

static int32_t start_the_fake_portal(
  const char* flash_path_or_null_for_a_temporary_file) {
  if(flash_file_open(
       &g_setup_flash_file, flash_path_or_null_for_a_temporary_file,
       SC_FAKE_PORTAL_FLASH_BYTES, SC_FAKE_PORTAL_FLASH_SECTOR_BYTES,
       SC_FAKE_PORTAL_FLASH_PAGE_BYTES, &g_setup_flash) != 0)
    return -1;
  g_fake_portal.platform = platform_posix(g_www);
  g_fake_portal.flash = &g_setup_flash;
  if(sc_fake_portal_start(&g_fake_portal) != 0) {
    flash_file_close(&g_setup_flash_file);
    return -1;
  }
  return 0;
}

static sc_api_route_result route_the_fakes_own_paths(
  void* context, const sc_conn_request* request_in, sc_api_reply* reply) {
  http_req request_on_the_stack_off_the_ram_budget;
  http_req* r = &request_on_the_stack_off_the_ram_budget;
  char copy[512], *seg[8];
  (void)context;
  if(sc_fake_portal_route(request_in, reply)) return SC_API_REPLIED;
  http_fill_request(r, request_in->head);
  r->body = request_in->body;
  r->body_length_bytes = request_in->body_length;
  int n =
    split_path_skipping_empty_segments(r->path, copy, sizeof copy, seg, 8);
  bool get = strcmp(r->method, "GET") == 0;
  bool post = strcmp(r->method, "POST") == 0;
  is_answered_as_an_update_route(r, reply, n, seg, get, post);
  return SC_API_REPLIED;
}

static bool is_the_app_busy(void* context) {
  (void)context;
  return sc_app_has_job();
}

static void trim_the_line_end(char* line) {
  line[strcspn(line, "\r\n")] = '\0';
}

static bool read_names_a_test_gives(sc_tls_names* names) {
  const char* path = getenv("FTWEBD_FAKE_TLS_NAMES");
  if(path == NULL) return false;
  FILE* file = fopen(path, "r");
  if(file == NULL) return false;
  char line[NAMES_FILE_LINE_BYTES];
  memset(names, 0, sizeof *names);
  while(fgets(line, sizeof line, file) != NULL) {
    struct in_addr address;
    trim_the_line_end(line);
    if(inet_pton(AF_INET, line, &address) == 1) {
      addresses_add_ipv4(names, address.s_addr);
    } else {
      addresses_add_dns_name(names, line);
    }
  }
  fclose(file);
  return true;
}
#endif

static void name_this_machine(sc_tls_names* names) {
#ifdef FTWEBD_FAKE
  if(read_names_a_test_gives(names)) return;
#endif
  addresses_name_this_machine(names);
}

static uint32_t certificate_day_today(void) {
  time_t now = time(NULL);
  return now > 0 ? (uint32_t)(now / SECONDS_PER_DAY) : 0;
}

static void forget_the_pem(uint8_t* pem_or_null) {
  if(pem_or_null == NULL) return;
  mbedtls_platform_zeroize(pem_or_null, OLD_PEM_BYTES_AT_MOST);
  free(pem_or_null);
}

static uint8_t* read_old_pem_or_null(const char* directory, const char* name,
                                     size_t* length_bytes) {
  char path[STATE_PATH_CAPACITY_BYTES];
  int written = snprintf(path, sizeof path, "%s/%s", directory, name);
  if(written < 0 || (size_t)written >= sizeof path) return NULL;
  FILE* file = fopen(path, "rb");
  if(file == NULL) return NULL;
  uint8_t* pem = malloc(OLD_PEM_BYTES_AT_MOST);
  size_t length = pem != NULL ? fread(pem, 1, OLD_PEM_BYTES_AT_MOST, file) : 0;
  bool is_whole = pem != NULL &&
                  ferror(file) == 0 &&
                  length > 0 &&
                  length < OLD_PEM_BYTES_AT_MOST;
  fclose(file);
  if(is_whole == false) {
    forget_the_pem(pem);
    return NULL;
  }
  *length_bytes = length;
  return pem;
}

static int32_t start_tls(const char* tls_dir) {
  if(make_dir(tls_dir) != 0 ||
     platform_posix_keep_the_tls_record_in(tls_dir) != 0)
    return -1;
  sc_tls_config config;
  memset(&config, 0, sizeof config);
  config.platform = platform_posix(g_www);
  config.certificate_day_since_1970 = certificate_day_today();
  config.is_remade_when_the_certificate_day_changes = false;
  uint8_t* old_key_pem_or_null =
    read_old_pem_or_null(tls_dir, OLD_KEY_FILE, &config.old_key_pem_length);
  uint8_t* old_certificate_pem_or_null = read_old_pem_or_null(
    tls_dir, OLD_CERTIFICATE_FILE, &config.old_certificate_pem_length);
  config.old_key_pem_or_null = old_key_pem_or_null;
  config.old_certificate_pem_or_null = old_certificate_pem_or_null;
  sc_tls_names names;
  name_this_machine(&names);
  int32_t started = sc_tls_init(&config, &names);
  forget_the_pem(old_key_pem_or_null);
  forget_the_pem(old_certificate_pem_or_null);
  return started;
}

static void say_scsi_start_message(void* context, const char* text) {
  (void)context;
  fprintf(stderr, "ftwebd: %s", text);
}

static void sync_the_microcode_flash_when_written(void) {
  bool is_synced = flash_file_sync_when_written(&g_microcode_flash_file) == 0;
  if(is_synced == false && g_has_said_the_microcode_sync_failed == false) {
    fprintf(stderr, "ftwebd: cannot sync %s/%s\n", g_state_dir,
            MICROCODE_FLASH_NAME);
  }
  g_has_said_the_microcode_sync_failed = is_synced == false;
}

static uint32_t tick(void) {
  sc_tls_set_certificate_day(certificate_day_today());
  uint32_t ms_until_next = sc_app_poll(control_now_ms());
  sync_the_microcode_flash_when_written();
  return ms_until_next;
}

static void poll_for(polled_fds* polled, int fd, short events) {
  if(polled->count == sizeof polled->fds / sizeof polled->fds[0]) return;
  struct pollfd* entry = &polled->fds[polled->count++];
  entry->fd = fd;
  entry->events = events;
  entry->revents = 0;
}

static void poll_for_the_connection(void* context, sc_net_handle handle,
                                    bool wants_read, bool wants_write) {
  short events = 0;
  if(wants_read) events |= POLLIN;
  if(wants_write) events |= POLLOUT;
  poll_for(context, net_posix_fd_of(handle), events);
}

static int poll_timeout_of(uint32_t ms_at_most_a_look) {
  return (int)ms_at_most_a_look;
}

static int32_t start_the_connection_table(int listening_nonblocking_fd) {
  sc_server_slot* slots = calloc(CONNECTION_SLOTS, sc_server_slot_bytes());
  sc_net_handle* waiting = calloc(CONNECTIONS_WAITING_MAX, sizeof *waiting);
  char* in_buffers = calloc(CONNECTION_SLOTS, CONNECTION_IN_BYTES);
  char* out_buffers = calloc(CONNECTION_SLOTS, CONNECTION_OUT_BYTES);
  if(slots == NULL ||
     waiting == NULL ||
     in_buffers == NULL ||
     out_buffers == NULL) {
    free(slots);
    free(waiting);
    free(in_buffers);
    free(out_buffers);
    return -1;
  }
  g_net_posix.listening_nonblocking_fd = listening_nonblocking_fd;
  g_net = net_posix_interface(&g_net_posix);
  memset(&g_server_config, 0, sizeof g_server_config);
  g_server_config.net = &g_net;
  g_server_config.connection = sc_app_conn_config();
  g_server_config.is_tls = g_is_tls;
  g_server_config.slots = slots;
  g_server_config.slot_count = CONNECTION_SLOTS;
  g_server_config.waiting = waiting;
  g_server_config.waiting_capacity = CONNECTIONS_WAITING_MAX;
  g_server_config.platform = platform_posix(g_www);
  g_server_config.in_buffers = in_buffers;
  g_server_config.in_bytes_per_slot = CONNECTION_IN_BYTES;
  g_server_config.out_buffers = out_buffers;
  g_server_config.out_bytes_per_slot = CONNECTION_OUT_BYTES;
  g_server_config.silent_slot_yields_after_ms =
    SC_APP_SILENT_CONNECTION_YIELDS_AFTER_MS;
  sc_server_init(&g_server, &g_server_config);
  platform_posix_count_the_connections_of(&g_server);
  return 0;
}

static void serve_until_stopped(void) {
  uint32_t ms_until_tick_due = NO_TICK_DUE;
  for(;;) {
    polled_fds polled;
    polled.count = 0;
    poll_for(&polled, g_net_posix.listening_nonblocking_fd, POLLIN);
    poll_for(&polled, net_posix_wake_fd(), POLLIN);
    sc_server_for_each_interest(&g_server, poll_for_the_connection, &polled);
    uint32_t timeout_ms = sc_server_ms_until_next_look(&g_server);
    if(ms_until_tick_due < timeout_ms) timeout_ms = ms_until_tick_due;
    int ready = poll(polled.fds, polled.count, poll_timeout_of(timeout_ms));
    if(ready < 0 && errno != EINTR) continue;
    if((polled.fds[WAKE_FD_INDEX].revents & POLLIN) != 0)
      net_posix_drain_wake();
    sc_server_poll_is_busy(&g_server, control_now_ms());
    ms_until_tick_due = tick();
  }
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
  sync_the_microcode_flash_when_written();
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

static void import_the_old_stored_file_then_the_given_one(void) {
  char old_stored[STATE_PATH_CAPACITY_BYTES];
  int written = snprintf(old_stored, sizeof old_stored, "%s/%s", g_state_dir,
                         OLD_STORED_MICROCODE_NAME);
  if(written >= 0 && (size_t)written < sizeof old_stored)
    import_microcode_file_if_none_stored(old_stored);
  if(g_microcode_to_import_or_null != NULL)
    import_microcode_file_if_none_stored(g_microcode_to_import_or_null);
}

typedef struct stop_signals {
  sigset_t blocked;
} stop_signals;

typedef struct ftwebd_options {
  const char* microcode_or_null;
  const char* tls_dir;
  uint32_t alive_ms;
  uint32_t ping_ms;
  const char* setup_flash_or_null;
  const char* update_dir_or_null;
} ftwebd_options;

static void stop_and_exit(void) {
  int32_t stopped = sc_app_stop();
  fflush(stdout);
  fflush(stderr);
  exit(stopped == 0 ? 0 : 1);
}

static void* wait_for_stop(void* argument) {
  const stop_signals* signals = argument;
  int signal_number;
  while(sigwait(&signals->blocked, &signal_number) != 0) {
  }
  stop_and_exit();
  return NULL;
}

static int32_t block_stop_signals(stop_signals* signals) {
  sigemptyset(&signals->blocked);
  sigaddset(&signals->blocked, SIGINT);
  sigaddset(&signals->blocked, SIGTERM);
  return pthread_sigmask(SIG_BLOCK, &signals->blocked, NULL) != 0 ? -1 : 0;
}

static int32_t catch_stop(stop_signals* signals) {
  pthread_t thread;
  if(pthread_create(&thread, NULL, wait_for_stop, signals) != 0) return -1;
  pthread_detach(thread);
  return 0;
}

static int32_t start_the_platform(const ftwebd_options* options) {
#ifdef FTWEBD_FAKE
  if(start_the_fake_portal(options->setup_flash_or_null) != 0) {
    fprintf(stderr, "ftwebd_fake: cannot open the setup flash file\n");
    return -1;
  }
#endif
  if(g_is_tls && start_tls(options->tls_dir) != 0) {
    fprintf(stderr, "ftwebd: no https (--no-tls for plain http)\n");
    return -1;
  }
  if(sc_ws_init_crypto() != 0) {
    fprintf(stderr, "ftwebd: crypto init failed (the data socket)\n");
    return -1;
  }
  io_host_init();
  if(io_scsi_init(say_scsi_start_message, NULL) != 0) return -1;
  if(net_posix_open_wake_pipe() != 0) {
    fprintf(stderr, "ftwebd: no wake pipe\n");
    return -1;
  }
  if(make_dir(g_state_dir) != 0) {
    fprintf(stderr, "ftwebd: cannot create %s (--state-dir)\n", g_state_dir);
    return -1;
  }
  open_the_microcode_flash();
  return 0;
}

static void drop_the_handshakes_for_the_new_certificate(void) {
  sc_server_drop_handshakes(&g_server);
}

static int32_t make_the_app_config(const ftwebd_options* options) {
  uint32_t random_run_id_for_the_page = 0;
  if(psa_generate_random((uint8_t*)&random_run_id_for_the_page,
                         sizeof random_run_id_for_the_page) != PSA_SUCCESS) {
    fprintf(stderr, "ftwebd: no random boot id\n");
    return -1;
  }
  memset(&g_app, 0, sizeof g_app);
  g_app.platform = platform_posix(g_www);
  g_app.microcode_data = &g_microcode_flash;
  g_app.microcode_data_mapped_or_null = NULL;
  g_app.known_microcode = ft_microcode_tested;
  g_app.known_microcode_count = ft_microcode_tested_count;
  g_app.run_id = random_run_id_for_the_page;
  g_app.version = FT_VERSION;
  g_app.controller_alive_ms = options->alive_ms;
  g_app.data_socket_ping_ms = options->ping_ms;
  g_app.redirect_fallback_host =
    NO_FALLBACK_HOST_ON_A_MACHINE_OF_MANY_ADDRESSES;
  g_microcode_to_import_or_null = options->microcode_or_null;
  g_app.before_the_first_open_or_null =
    import_the_old_stored_file_then_the_given_one;
  g_app.name_this_machine = name_this_machine;
  g_app.after_a_new_certificate = drop_the_handshakes_for_the_new_certificate;
#ifdef FTWEBD_FAKE
  know_the_tested_images_and_the_synthetic_one(&g_app);
  fill_outputs_test_knobs_from_the_environment(&g_app.outputs_test_knobs);
  g_app.extra_route_or_null = route_the_fakes_own_paths;
  g_app.extra_tick_or_null = update_step_then_ms_until_next;
#endif
  return 0;
}

static int32_t start_ftwebd(const ftwebd_options* options,
                            stop_signals* signals) {
  if(block_stop_signals(signals) != 0) {
    fprintf(stderr, "ftwebd: cannot block the stop signals\n");
    return -1;
  }
  if(start_the_platform(options) != 0) return -1;
  if(make_the_app_config(options) != 0) return -1;
  if(sc_app_start(&g_app) != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
#ifdef FTWEBD_FAKE
  if(options->update_dir_or_null != NULL &&
     update_init(options->update_dir_or_null, is_the_app_busy, NULL,
                 sc_app_events()) != 0)
    return -1;
#endif
  if(catch_stop(signals) != 0) {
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
  static stop_signals signals;
  if(start_ftwebd(&options, &signals) != 0) return 1;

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
    sc_app_stop();
    return 1;
  }
  fcntl(ls, F_SETFL, fcntl(ls, F_GETFL) | O_NONBLOCK);
  if(start_the_connection_table(ls) != 0) {
    fprintf(stderr, "ftwebd: no memory for the connection table\n");
    sc_app_stop();
    return 1;
  }
  printf("ftwebd: %s://<this machine>:%d/\n", g_is_tls ? "https" : "http",
         ntohs(a.sin_port));
  fflush(stdout);
  serve_until_stopped();
  return 0;
}
