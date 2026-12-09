/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>
#include <direct.h>
#include <errno.h>
#include <psa/crypto.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "addresses_windows.h"
#include "flash_file_windows.h"
#include "ft_microcode.h"
#include "ft_version.h"
#include "io_scsi.h"
#include "net_windows.h"
#include "platform_windows.h"
#include "sc_api.h"
#include "sc_app.h"
#include "sc_flash.h"
#include "sc_microcode.h"
#include "sc_microcode_store.h"
#include "sc_server.h"
#include "sc_tls.h"
#include "sc_ws.h"

#define DEFAULT_PORT 8080
#define DEFAULT_FOLDER "."
#define DEFAULT_WWW "www"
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
#define NO_FALLBACK_HOST_ON_A_MACHINE_OF_MANY_ADDRESSES ""
#define SECONDS_PER_DAY 86400
#define CONNECTION_SLOTS 64
#define CONNECTIONS_WAITING_MAX 64
#define CONNECTION_IN_BYTES 2048
#define CONNECTION_OUT_BYTES 16384
#define LISTEN_AND_WAKE_SOCKETS 2
#define WAKE_SOCKET_INDEX 1
#define LISTEN_BACKLOG 16
#define NO_TICK_DUE UINT32_MAX
#define SLEEP_GRANULARITY_THE_MOTION_POLLS_NEED_MS 1
#define SESSION_ALIVE_MS_AT_LEAST 100
#define SOCKET_PING_MS_AT_LEAST 100
#define SOCKET_PING_MS_AT_MOST 60000
#define LAST_PORT 65535
#define EXIT_USAGE 2

typedef char a_connection_holds_a_whole_pull_of_the_app
  [CONNECTION_OUT_BYTES >= SC_APP_CONNECTION_OUT_BYTES_MIN ? 1 : -1];
typedef char
  a_look_fits_a_poll_timeout[SC_SERVER_IDLE_LOOK_MS <= INT32_MAX ? 1 : -1];

static const char* g_www = DEFAULT_WWW;
static const char* g_state_dir = DEFAULT_FOLDER;
static flash_file_windows g_microcode_flash_file;
static sc_flash g_microcode_flash;
static const char* g_microcode_to_import_or_null;
static sc_app_config g_app;
static bool g_has_said_the_microcode_sync_failed;
static bool g_is_tls = true;
static net_windows g_net_windows;
static sc_net g_net;
static sc_server_config g_server_config;
static sc_server g_server;
static volatile LONG g_is_stopping;

typedef struct polled_sockets {
  WSAPOLLFD sockets[LISTEN_AND_WAKE_SOCKETS + CONNECTION_SLOTS];
  ULONG count;
} polled_sockets;

typedef struct ftwebd_options {
  int port;
  const char* microcode_or_null;
  const char* tls_dir;
  uint32_t alive_ms;
  uint32_t ping_ms;
} ftwebd_options;

static int32_t make_dir(const char* path) {
  return _mkdir(path) != 0 && errno != EEXIST ? -1 : 0;
}

static void list_the_addresses(sc_machine_addresses* addresses) {
  addresses_windows_of_this_machine(addresses);
}

static uint32_t certificate_day_today(void) {
  time_t now = time(NULL);
  return now > 0 ? (uint32_t)(now / SECONDS_PER_DAY) : 0;
}

static int32_t start_tls(const char* tls_dir) {
  if(make_dir(tls_dir) != 0 ||
     platform_windows_keep_the_tls_record_in(tls_dir) != 0)
    return -1;
  sc_tls_config config;
  memset(&config, 0, sizeof config);
  config.platform = platform_windows(g_www);
  config.certificate_day_since_1970 = certificate_day_today();
  config.is_remade_when_the_certificate_day_changes = false;
  config.old_key_pem_or_null = NULL;
  config.old_certificate_pem_or_null = NULL;
  sc_machine_addresses addresses;
  list_the_addresses(&addresses);
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  return sc_tls_init(&config, &names);
}

static void say_scsi_start_message(void* context, const char* text) {
  (void)context;
  fprintf(stderr, "ftwebd: %s", text);
}

static void sync_the_microcode_flash_when_written(void) {
  bool is_synced =
    flash_file_windows_sync_when_written(&g_microcode_flash_file) == 0;
  if(is_synced == false && g_has_said_the_microcode_sync_failed == false) {
    fprintf(stderr, "ftwebd: cannot sync %s/%s\n", g_state_dir,
            MICROCODE_FLASH_NAME);
  }
  g_has_said_the_microcode_sync_failed = is_synced == false;
}

static uint32_t tick(void) {
  sc_tls_set_certificate_day(certificate_day_today());
  uint32_t ms_until_next = sc_app_poll(platform_windows_now_ms());
  sync_the_microcode_flash_when_written();
  return ms_until_next;
}

static void poll_for(polled_sockets* polled, uintptr_t socket_number,
                     SHORT events) {
  if(polled->count == sizeof polled->sockets / sizeof polled->sockets[0])
    return;
  WSAPOLLFD* entry = &polled->sockets[polled->count++];
  entry->fd = (SOCKET)socket_number;
  entry->events = events;
  entry->revents = 0;
}

static void poll_for_the_connection(void* context, sc_net_handle handle,
                                    bool wants_read, bool wants_write) {
  SHORT events = 0;
  if(wants_read) events |= POLLIN;
  if(wants_write) events |= POLLOUT;
  poll_for(context, net_windows_socket_of(handle), events);
}

static int32_t start_the_connection_table(uintptr_t listening_socket) {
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
  g_net_windows.listening_nonblocking_socket = listening_socket;
  g_net = net_windows_interface(&g_net_windows);
  memset(&g_server_config, 0, sizeof g_server_config);
  g_server_config.net = &g_net;
  g_server_config.connection = sc_app_conn_config();
  g_server_config.is_tls = g_is_tls;
  g_server_config.slots = slots;
  g_server_config.slot_count = CONNECTION_SLOTS;
  g_server_config.waiting = waiting;
  g_server_config.waiting_capacity = CONNECTIONS_WAITING_MAX;
  g_server_config.platform = platform_windows(g_www);
  g_server_config.in_buffers = in_buffers;
  g_server_config.in_bytes_per_slot = CONNECTION_IN_BYTES;
  g_server_config.out_buffers = out_buffers;
  g_server_config.out_bytes_per_slot = CONNECTION_OUT_BYTES;
  g_server_config.silent_slot_yields_after_ms =
    SC_APP_SILENT_CONNECTION_YIELDS_AFTER_MS;
  sc_server_init(&g_server, &g_server_config);
  if(g_is_tls) sc_app_renew_the_handshakes_of(&g_server);
  platform_windows_count_the_connections_of(&g_server);
  return 0;
}

static void serve_until_stopped(void) {
  uint32_t ms_until_tick_due = NO_TICK_DUE;
  for(;;) {
    polled_sockets polled;
    polled.count = 0;
    poll_for(&polled, g_net_windows.listening_nonblocking_socket, POLLIN);
    poll_for(&polled, net_windows_wake_socket(), POLLIN);
    sc_server_for_each_interest(&g_server, poll_for_the_connection, &polled);
    uint32_t timeout_ms = sc_server_ms_until_next_look(&g_server);
    if(ms_until_tick_due < timeout_ms) timeout_ms = ms_until_tick_due;
    WSAPoll(polled.sockets, polled.count, (INT)timeout_ms);
    if((polled.sockets[WAKE_SOCKET_INDEX].revents & POLLIN) != 0)
      net_windows_drain_wake();
    sc_server_poll_is_busy(&g_server, platform_windows_now_ms());
    ms_until_tick_due = tick();
  }
}

static void usage(void) {
  fprintf(stderr,
          "usage: ftwebd [--port 8080] [--www www] [--microcode file]\n"
          "              [--session-alive-ms 30000] [--socket-ping-ms 15000]\n"
          "              [--tls-dir .] [--tls | --no-tls] [--state-dir .]\n"
          "       ftwebd --version\n");
}

static void open_the_microcode_flash(void) {
  char path[STATE_PATH_CAPACITY_BYTES];
  int written =
    snprintf(path, sizeof path, "%s/%s", g_state_dir, MICROCODE_FLASH_NAME);
  bool is_path_whole = written >= 0 && (size_t)written < sizeof path;
  if(is_path_whole && flash_file_windows_open(&g_microcode_flash_file, path,
                                              MICROCODE_FLASH_BYTES,
                                              FLASH_SECTOR_BYTES_AS_ON_THE_PICO,
                                              FLASH_PAGE_BYTES_AS_ON_THE_PICO,
                                              &g_microcode_flash) == 0)
    return;
  memset(&g_microcode_flash, 0, sizeof g_microcode_flash);
  g_microcode_flash_file.file_handle_or_null_when_closed = NULL;
  fprintf(stderr, "ftwebd: cannot open %s/%s: no microcode store\n",
          g_state_dir, MICROCODE_FLASH_NAME);
}

static void import_microcode_file_if_none_stored(const char* path) {
  if(sc_microcode_is_stored()) return;
  FILE* file = fopen(path, "rb");
  if(file == NULL) {
    if(errno != ENOENT)
      sc_app_import_microcode_if_none_stored(path, NULL, 0, strerror(errno));
    return;
  }
  uint8_t* image = malloc(READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE);
  if(image == NULL) {
    fclose(file);
    sc_app_import_microcode_if_none_stored(path, NULL, 0, "out of memory");
    return;
  }
  size_t length = fread(image, 1, READ_LIMIT_BYTES_TO_SEE_A_LONGER_FILE, file);
  bool is_read = ferror(file) == 0;
  fclose(file);
  if(sc_app_import_microcode_if_none_stored(path, is_read ? image : NULL,
                                            length, "a read error") == 0)
    sync_the_microcode_flash_when_written();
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

static bool is_a_stop_request(DWORD console_event) {
  return console_event == CTRL_C_EVENT ||
         console_event == CTRL_BREAK_EVENT ||
         console_event == CTRL_CLOSE_EVENT;
}

static BOOL WINAPI stop_on_ctrl_c_or_close(DWORD console_event) {
  if(is_a_stop_request(console_event) == false) return FALSE;
  if(InterlockedExchange(&g_is_stopping, 1) != 0) return TRUE;
  int32_t stopped = sc_app_stop();
  fflush(stdout);
  fflush(stderr);
  ExitProcess(stopped == 0 ? 0 : 1);
  return TRUE;
}

static int32_t start_the_platform(const ftwebd_options* options) {
  timeBeginPeriod(SLEEP_GRANULARITY_THE_MOTION_POLLS_NEED_MS);
  if(net_windows_start_winsock() != 0) {
    fprintf(stderr, "ftwebd: no Winsock 2.2\n");
    return -1;
  }
  if(g_is_tls && start_tls(options->tls_dir) != 0) {
    fprintf(stderr, "ftwebd: no https (--no-tls for plain http)\n");
    return -1;
  }
  if(sc_ws_init_crypto() != 0) {
    fprintf(stderr, "ftwebd: crypto init failed (the data socket)\n");
    return -1;
  }
  if(io_scsi_init(say_scsi_start_message, NULL) != 0) return -1;
  if(net_windows_open_wake_socket() != 0) {
    fprintf(stderr, "ftwebd: no wake socket\n");
    return -1;
  }
  if(make_dir(g_state_dir) != 0) {
    fprintf(stderr, "ftwebd: cannot create %s (--state-dir)\n", g_state_dir);
    return -1;
  }
  open_the_microcode_flash();
  return 0;
}

static int32_t make_the_app_config(const ftwebd_options* options) {
  uint32_t random_run_id_for_the_page = 0;
  if(psa_generate_random((uint8_t*)&random_run_id_for_the_page,
                         sizeof random_run_id_for_the_page) != PSA_SUCCESS) {
    fprintf(stderr, "ftwebd: no random boot id\n");
    return -1;
  }
  memset(&g_app, 0, sizeof g_app);
  g_app.platform = platform_windows(g_www);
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
  g_app.list_the_addresses = list_the_addresses;
  return 0;
}

static int32_t start_ftwebd(const ftwebd_options* options) {
  if(start_the_platform(options) != 0) return -1;
  if(make_the_app_config(options) != 0) return -1;
  if(sc_app_start(&g_app) != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
  if(SetConsoleCtrlHandler(stop_on_ctrl_c_or_close, TRUE) == FALSE) {
    fprintf(stderr, "ftwebd: cannot catch Ctrl+C\n");
    return -1;
  }
  return 0;
}

typedef enum option_answer {
  OPTION_TAKEN,
  OPTION_TAKEN_WITH_ITS_VALUE,
  OPTION_UNKNOWN
} option_answer;

static option_answer take_option(const char* name, const char* value_or_null,
                                 ftwebd_options* options, long* alive_ms,
                                 long* ping_ms) {
  if(strcmp(name, "--no-tls") == 0) {
    g_is_tls = false;
    return OPTION_TAKEN;
  }
  if(strcmp(name, "--tls") == 0) {
    g_is_tls = true;
    return OPTION_TAKEN;
  }
  if(value_or_null == NULL) return OPTION_UNKNOWN;
  if(strcmp(name, "--port") == 0)
    options->port = atoi(value_or_null);
  else if(strcmp(name, "--www") == 0)
    g_www = value_or_null;
  else if(strcmp(name, "--microcode") == 0)
    options->microcode_or_null = value_or_null;
  else if(strcmp(name, "--session-alive-ms") == 0)
    *alive_ms = atol(value_or_null);
  else if(strcmp(name, "--tls-dir") == 0)
    options->tls_dir = value_or_null;
  else if(strcmp(name, "--socket-ping-ms") == 0)
    *ping_ms = atol(value_or_null);
  else if(strcmp(name, "--state-dir") == 0)
    g_state_dir = value_or_null;
  else
    return OPTION_UNKNOWN;
  return OPTION_TAKEN_WITH_ITS_VALUE;
}

static int32_t read_options(int argc, char** argv, ftwebd_options* options) {
  long alive_ms = SC_SESSION_ALIVE_MS;
  long ping_ms = SC_API_SOCKET_PING_MS;
  memset(options, 0, sizeof *options);
  options->port = DEFAULT_PORT;
  options->tls_dir = DEFAULT_FOLDER;
  for(int i = 1; i < argc; i++) {
    const char* value_or_null = i + 1 < argc ? argv[i + 1] : NULL;
    switch(take_option(argv[i], value_or_null, options, &alive_ms, &ping_ms)) {
      case OPTION_TAKEN:
        break;
      case OPTION_TAKEN_WITH_ITS_VALUE:
        i++;
        break;
      case OPTION_UNKNOWN:
        return -1;
    }
  }
  if(options->port < 0 ||
     options->port > LAST_PORT ||
     alive_ms < SESSION_ALIVE_MS_AT_LEAST ||
     alive_ms > SC_SESSION_ALIVE_MS ||
     ping_ms < SOCKET_PING_MS_AT_LEAST ||
     ping_ms > SOCKET_PING_MS_AT_MOST)
    return -1;
  options->alive_ms = (uint32_t)alive_ms;
  options->ping_ms = (uint32_t)ping_ms;
  return 0;
}

static bool is_readable(const char* path) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return false;
  fclose(file);
  return true;
}

static SOCKET listen_on(int port, uint16_t* bound_port) {
  SOCKET listening = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if(listening == INVALID_SOCKET) return INVALID_SOCKET;
  BOOL yes = TRUE;
  setsockopt(listening, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&yes,
             sizeof yes);
  struct sockaddr_in address;
  memset(&address, 0, sizeof address);
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = htons((u_short)port);
  int bound_length = sizeof address;
  u_long is_nonblocking = 1;
  if(bind(listening, (struct sockaddr*)&address, sizeof address) != 0 ||
     listen(listening, LISTEN_BACKLOG) != 0 ||
     getsockname(listening, (struct sockaddr*)&address, &bound_length) != 0 ||
     ioctlsocket(listening, FIONBIO, &is_nonblocking) != 0) {
    closesocket(listening);
    return INVALID_SOCKET;
  }
  SetHandleInformation((HANDLE)listening, HANDLE_FLAG_INHERIT, 0);
  *bound_port = ntohs(address.sin_port);
  return listening;
}

int main(int argc, char** argv) {
  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ftwebd %s\n", FT_VERSION);
    return 0;
  }
  ftwebd_options options;
  if(read_options(argc, argv, &options) != 0) {
    usage();
    return EXIT_USAGE;
  }
  if(options.microcode_or_null != NULL &&
     is_readable(options.microcode_or_null) == false) {
    fprintf(stderr, "ftwebd: no microcode at %s (--microcode)\n",
            options.microcode_or_null);
    return 1;
  }
  if(start_ftwebd(&options) != 0) return 1;
  uint16_t bound_port = 0;
  SOCKET listening = listen_on(options.port, &bound_port);
  if(listening == INVALID_SOCKET) {
    fprintf(stderr, "ftwebd: cannot listen on port %d\n", options.port);
    sc_app_stop();
    return 1;
  }
  if(start_the_connection_table((uintptr_t)listening) != 0) {
    fprintf(stderr, "ftwebd: no memory for the connection table\n");
    sc_app_stop();
    return 1;
  }
  printf("ftwebd: %s://localhost:%u/ on this PC, or this PC's address\n",
         g_is_tls ? "https" : "http", (unsigned)bound_port);
  fflush(stdout);
  serve_until_stopped();
  return 0;
}
