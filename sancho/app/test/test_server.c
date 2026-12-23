/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft.h"
#include "ft_focus.h"
#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_app.h"
#include "sc_conn.h"
#include "sc_data.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_net.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "sc_server.h"
#include "sc_tls.h"
#include "test/ftest.h"

#define SLOTS 4
#define WAITING 8
#define FAKE_CONNECTIONS_MAX 24
#define PIPE_BYTES 32768
#define SEND_ROOM_UNLIMITED SIZE_MAX
#define ANSWER_BYTES 8192
#define SERVED_TEXT_BYTES 256
#define LOG_TEXT_BYTES 4096
#define RECORD_BYTES_MAX 4096
#define IDLE_CLOSE_MS 30000
#define API_ALIVE_MS 30000
#define API_SOCKET_PING_MS 15000
#define QUEUE_LAMP_FULL 255
#define BOOT_ID 7
#define CERTIFICATE_DAY 20000
#define IPV4_BYTES 4
#define TURNS_MAX 200
#define START_MS 1000
#define BROWSER_TURN_MS 5
#define BROWSER_CONNECTIONS_AT_ONCE 6
#define REQUEST_PATH_BYTES 32
#define EVENTS_PATH "/api/tasks/events"
#define CONNECTION_IN_BYTES 2048
#define CONNECTION_OUT_BYTES 16384
#define PLAINTEXT_BEYOND_ONE_CONNECTION_READ (CONNECTION_IN_BYTES + 1000)
#define PIPELINED_FILLER 'x'
#define BYTES_SENT_BEFORE_THE_PEER_STALLS 16
#define TEST_NAMES_DNS "scanner.local"
#define SILENT_SLOTS_YIELD_AT_ONCE_MS 0
#define HANDSHAKE_DONE_AFTER_ADMISSION_MS 1500
#define IDLE_LOOKS_SHORT_OF_THE_IDLE_CLOSE 10

typedef char pipe_fits_int32_t[PIPE_BYTES <= INT32_MAX ? 1 : -1];
typedef char the_idle_looks_end_before_the_idle_close
  [IDLE_LOOKS_SHORT_OF_THE_IDLE_CLOSE * SC_SERVER_IDLE_LOOK_MS < IDLE_CLOSE_MS
     ? 1
     : -1];
typedef char
  more_browser_connections_than_slots[BROWSER_CONNECTIONS_AT_ONCE > SLOTS ? 1
                                                                          : -1];

typedef struct byte_pipe {
  uint8_t bytes[PIPE_BYTES];
  size_t read_at;
  size_t written;
} byte_pipe;

typedef struct fake_connection {
  bool is_closed;
  bool is_closed_gracefully;
  bool has_stopped_sending;
  bool has_the_client_left;
  bool is_broken;
  size_t send_room;
  uint32_t first_send;
  uint32_t unacknowledged_timeout_ms;
  uint32_t flushes;
  uint32_t local_ipv4_network_order;
  byte_pipe to_server;
  byte_pipe to_client;
} fake_connection;

typedef struct fake_net {
  fake_connection connections[FAKE_CONNECTIONS_MAX];
  uint32_t connected;
  uint32_t taken;
  uint32_t sends_started;
} fake_net;

typedef struct fake_store {
  uint8_t record[RECORD_BYTES_MAX];
  size_t length;
  bool has_record;
  char log[LOG_TEXT_BYTES];
} fake_store;

typedef struct tls_client {
  mbedtls_ssl_context ssl;
  uint32_t client;
} tls_client;

typedef struct interest_seen {
  bool is_seen[FAKE_CONNECTIONS_MAX];
  bool wants_read[FAKE_CONNECTIONS_MAX];
  bool wants_write[FAKE_CONNECTIONS_MAX];
  uint32_t count;
} interest_seen;

static fake_net g_net;
static fake_store g_store;
static uint32_t g_now_ms;
static sc_tls_config g_tls_config;
static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_random;
static mbedtls_ssl_config g_client_settings;

static sc_api g_api;
static sc_queue g_queue;
static sc_ledger g_ledger;
static sc_focusmap g_focusmap;
static sc_events g_events;
static sc_data g_data;

static sc_server_slot g_slots[SLOTS];
static sc_net_handle g_waiting[WAITING];
static sc_server_config g_server_config;
static sc_server g_server;
static uint32_t g_local_address_the_route_saw;

static void push(byte_pipe* pipe, const void* bytes, size_t n) {
  CHECK(pipe->written + n <= sizeof pipe->bytes);
  memcpy(pipe->bytes + pipe->written, bytes, n);
  pipe->written += n;
}

static size_t unread(const byte_pipe* pipe) {
  return pipe->written - pipe->read_at;
}

static size_t pull(byte_pipe* pipe, void* bytes, size_t n) {
  size_t waiting = unread(pipe);
  size_t taken = n < waiting ? n : waiting;
  memcpy(bytes, pipe->bytes + pipe->read_at, taken);
  pipe->read_at += taken;
  if(pipe->read_at == pipe->written) {
    pipe->read_at = 0;
    pipe->written = 0;
  }
  return taken;
}

static fake_connection* open_connection_of(sc_net_handle handle) {
  CHECK(handle < g_net.connected);
  fake_connection* connection = &g_net.connections[handle];
  CHECK(connection->is_closed == false);
  return connection;
}

static bool take_accepted(void* context, sc_net_handle* handle_out) {
  (void)context;
  if(g_net.taken == g_net.connected) return false;
  *handle_out = g_net.taken++;
  return true;
}

static int32_t nothing_to_read(const fake_connection* connection) {
  if(connection->has_the_client_left) return 0;
  return SC_NET_AGAIN;
}

static int32_t peek_first_byte(void* context, sc_net_handle handle,
                               uint8_t* byte_out) {
  (void)context;
  fake_connection* connection = open_connection_of(handle);
  if(connection->is_broken) return -1;
  if(unread(&connection->to_server) == 0) return nothing_to_read(connection);
  *byte_out = connection->to_server.bytes[connection->to_server.read_at];
  return 1;
}

static int32_t receive(void* context, sc_net_handle handle, uint8_t* bytes,
                       size_t n) {
  (void)context;
  fake_connection* connection = open_connection_of(handle);
  if(connection->is_broken) return -1;
  if(unread(&connection->to_server) == 0) return nothing_to_read(connection);
  return (int32_t)pull(&connection->to_server, bytes, n);
}

static int32_t send_to_the_client(void* context, sc_net_handle handle,
                                  const uint8_t* bytes, size_t n) {
  (void)context;
  fake_connection* connection = open_connection_of(handle);
  if(connection->is_broken) return -1;
  size_t room = n < connection->send_room ? n : connection->send_room;
  if(room == 0) return SC_NET_AGAIN;
  if(connection->first_send == 0)
    connection->first_send = ++g_net.sends_started;
  push(&connection->to_client, bytes, room);
  if(connection->send_room != SEND_ROOM_UNLIMITED)
    connection->send_room -= room;
  return (int32_t)room;
}

static void set_unacknowledged_data_timeout(void* context, sc_net_handle handle,
                                            uint32_t ms) {
  (void)context;
  open_connection_of(handle)->unacknowledged_timeout_ms = ms;
}

static uint32_t local_address(void* context, sc_net_handle handle) {
  (void)context;
  return open_connection_of(handle)->local_ipv4_network_order;
}

static void flush(void* context, sc_net_handle handle) {
  (void)context;
  open_connection_of(handle)->flushes++;
}

static void close_connection(void* context, sc_net_handle handle,
                             bool is_graceful) {
  (void)context;
  fake_connection* connection = open_connection_of(handle);
  connection->is_closed = true;
  connection->is_closed_gracefully = is_graceful;
}

static void stop_sending(void* context, sc_net_handle handle) {
  (void)context;
  open_connection_of(handle)->has_stopped_sending = true;
}

static const sc_net g_fake_net_that_lingers = {
  .context = &g_net,
  .take_accepted_or_false = take_accepted,
  .peek_first_byte = peek_first_byte,
  .receive = receive,
  .send = send_to_the_client,
  .set_unacknowledged_data_timeout = set_unacknowledged_data_timeout,
  .local_ipv4_network_order = local_address,
  .flush_or_null = flush,
  .close = close_connection,
  .stop_sending_or_null = stop_sending,
};

static const sc_net g_fake_net = {
  .context = &g_net,
  .take_accepted_or_false = take_accepted,
  .peek_first_byte = peek_first_byte,
  .receive = receive,
  .send = send_to_the_client,
  .set_unacknowledged_data_timeout = set_unacknowledged_data_timeout,
  .local_ipv4_network_order = local_address,
  .flush_or_null = flush,
  .close = close_connection,
};

static uint32_t read_the_test_clock(void* context) {
  (void)context;
  return g_now_ms;
}

static int32_t fill_counting_bytes(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  for(size_t index = 0; index < n; index++) bytes[index] = (uint8_t)index;
  return 0;
}

static void keep_log_line(void* context, const char* line) {
  (void)context;
  size_t used = strlen(g_store.log);
  snprintf(g_store.log + used, sizeof g_store.log - used, "%s\n", line);
}

static int32_t write_record(void* context, const char* name, const char* bytes,
                            size_t n) {
  (void)context;
  CHECK(strcmp(name, SC_TLS_RECORD_NAME) == 0);
  CHECK(n <= sizeof g_store.record);
  memcpy(g_store.record, bytes, n);
  g_store.length = n;
  g_store.has_record = true;
  return 0;
}

static const char* borrow_record(void* context, const char* name,
                                 size_t* length_bytes) {
  (void)context;
  if(strcmp(name, SC_TLS_RECORD_NAME) != 0 || g_store.has_record == false)
    return NULL;
  *length_bytes = g_store.length;
  return (const char*)g_store.record;
}

static void give_back_record(void* context, const char* bytes) {
  (void)context;
  (void)bytes;
}

static const sc_platform g_platform = {
  .now_ms = read_the_test_clock,
  .random = fill_counting_bytes,
  .log = keep_log_line,
  .store_write_atomically = write_record,
  .borrow_record_or_null = borrow_record,
  .give_back_record_or_null = give_back_record,
};

static uint32_t times_logged(const char* line) {
  uint32_t count = 0;
  for(const char* at = strstr(g_store.log, line); at != NULL;
      at = strstr(at + 1, line)) {
    count++;
  }
  return count;
}

static bool has(const char* text, const char* part) {
  return strstr(text, part) != NULL;
}

static void redirect_to_https_as_the_app_does(const sc_conn_request* request,
                                              sc_api_reply* reply) {
  char location[SC_API_FIXED_MAX];
  const sc_http_request* head = request->head;
  const char* host = head->host != NULL ? head->host : "";
  ft_err error;
  if(sc_app_redirect_location(location, sizeof location, host, head->raw_target,
                              true, &error) != 0) {
    sc_api_reply_error(reply, 400, error.message);
    return;
  }
  sc_api_reply_redirect(reply, location);
}

static sc_api_route_result route_for_the_test(void* context,
                                              const sc_conn_request* request,
                                              sc_api_reply* reply) {
  (void)context;
  const sc_http_request* head = request->head;
  g_local_address_the_route_saw = request->local_ipv4_network_order;
  if(request->is_plain_http_on_https_port) {
    redirect_to_https_as_the_app_does(request, reply);
    return SC_API_REPLIED;
  }
  if(strcmp(head->decoded_path, EVENTS_PATH) == 0) {
    sc_api_request events = {
      head->method,       head->decoded_path,  head->raw_query,
      head->token,        head->if_none_match, head->last_event_id,
      head->is_websocket, request->body,       request->body_length};
    return sc_api_route(&g_api, &events, reply);
  }
  char text[SERVED_TEXT_BYTES];
  int length = snprintf(text, sizeof text, "served %s", head->decoded_path);
  CHECK(length > 0 && (size_t)length < sizeof text);
  sc_api_reply_bytes(reply, 200, "text/plain", NULL, text, (size_t)length);
  return SC_API_REPLIED;
}

static sc_conn_body_destination take_every_body_in_memory(
  void* context, const sc_conn_request* request, sc_api_reply* refusal) {
  (void)context;
  size_t length = request->head->content_length;
  char* memory = length > 0 ? malloc(length + 1) : NULL;
  return sc_conn_body_in_memory_or_503(memory, length, refusal);
}

static void give_body_memory(void* context, char* body) {
  (void)context;
  free(body);
}

static int32_t refuse_websockets(const char* key, char* out, size_t capacity) {
  (void)key;
  (void)out;
  (void)capacity;
  return -1;
}

static void* take_from_the_heap(void* context, size_t bytes) {
  (void)context;
  return malloc(bytes);
}

static void give_back_to_the_heap(void* context, void* bytes) {
  (void)context;
  free(bytes);
}

static const sc_conn_config g_connection = {
  .api = &g_api,
  .route = route_for_the_test,
  .choose_the_body_destination = take_every_body_in_memory,
  .give_body_memory = give_body_memory,
  .memory = {take_from_the_heap, give_back_to_the_heap, NULL},
  .websocket_reply = refuse_websockets,
  .idle_close_ms = IDLE_CLOSE_MS,
};

static int32_t check_every_file(void* context, const char* file_name,
                                const char* text, size_t text_length,
                                char reason[SC_API_REASON_MAX]) {
  (void)context;
  (void)file_name;
  (void)text;
  (void)text_length;
  (void)reason;
  return 0;
}

static void start_the_api(void) {
  sc_queue_config queue;
  memset(&queue, 0, sizeof queue);
  queue.lens = &ft_lens_default;
  queue.lamp = QUEUE_LAMP_FULL;
  queue.ledger = &g_ledger;
  sc_ledger_init(&g_ledger, BOOT_ID);
  sc_queue_init(&g_queue, &queue);
  sc_focusmap_init(&g_focusmap, NULL, NULL);
  sc_events_init(&g_events, BOOT_ID);
  sc_api_config api;
  memset(&api, 0, sizeof api);
  api.queue = &g_queue;
  api.ledger = &g_ledger;
  api.focusmap = &g_focusmap;
  api.events = &g_events;
  api.platform = &g_platform;
  api.controller_alive_ms = API_ALIVE_MS;
  api.version = "test";
  api.check_file = check_every_file;
  api.data_ring = &g_data;
  api.data_socket_ping_ms = API_SOCKET_PING_MS;
  sc_api_init(&g_api, &api);
}

static void stop_the_api(void) {
  sc_queue_destroy(&g_queue);
  sc_ledger_destroy(&g_ledger);
  sc_focusmap_destroy(&g_focusmap);
}

static uint32_t network_order(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  uint8_t bytes[IPV4_BYTES] = {a, b, c, d};
  uint32_t address;
  memcpy(&address, bytes, sizeof address);
  return address;
}

static sc_tls_names the_scanners_names(void) {
  sc_tls_names names;
  memset(&names, 0, sizeof names);
  snprintf(names.dns[names.dns_count++], SC_TLS_DNS_NAME_BYTES, "%s",
           TEST_NAMES_DNS);
  names.ipv4_network_order[names.ipv4_count++] = network_order(192, 0, 2, 10);
  return names;
}

static void set_up_tls_once(void) {
  if(sc_tls_ssl_config_or_null() != NULL) return;
  memset(&g_tls_config, 0, sizeof g_tls_config);
  g_tls_config.platform = &g_platform;
  g_tls_config.certificate_day_since_1970 = CERTIFICATE_DAY;
  sc_tls_names names = the_scanners_names();
  CHECK(sc_tls_init(&g_tls_config, &names) == 0);
  CHECK(sc_tls_ssl_config_or_null() != NULL);
}

static void seed_the_client_random_bits(void) {
  static const char personal[] = "test_server";
  mbedtls_entropy_init(&g_entropy);
  mbedtls_ctr_drbg_init(&g_random);
  CHECK(mbedtls_ctr_drbg_seed(&g_random, mbedtls_entropy_func, &g_entropy,
                              (const unsigned char*)personal,
                              sizeof personal - 1) == 0);
}

static void configure_the_tls_clients(void) {
  mbedtls_ssl_config_init(&g_client_settings);
  CHECK(mbedtls_ssl_config_defaults(&g_client_settings, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) == 0);
  mbedtls_ssl_conf_rng(&g_client_settings, mbedtls_ctr_drbg_random, &g_random);
  mbedtls_ssl_conf_authmode(&g_client_settings, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_min_tls_version(&g_client_settings,
                                   MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(&g_client_settings,
                                   MBEDTLS_SSL_VERSION_TLS1_2);
}

static void start_a_server_with_slots(bool is_tls, uint32_t slot_count) {
  CHECK(slot_count <= SLOTS);
  memset(&g_net, 0, sizeof g_net);
  memset(&g_server_config, 0, sizeof g_server_config);
  g_server_config.net = &g_fake_net;
  g_server_config.connection = &g_connection;
  g_server_config.is_tls = is_tls;
  g_server_config.slots = g_slots;
  g_server_config.slot_count = slot_count;
  g_server_config.waiting = g_waiting;
  g_server_config.waiting_capacity = WAITING;
  g_server_config.platform = &g_platform;
  g_server_config.sizes.in_bytes = CONNECTION_IN_BYTES;
  g_server_config.sizes.out_bytes = CONNECTION_OUT_BYTES;
  g_server_config.silent_slot_yields_after_ms =
    SC_APP_SILENT_CONNECTION_YIELDS_AFTER_MS;
  sc_server_init(&g_server, &g_server_config);
  g_store.log[0] = '\0';
  g_now_ms = START_MS;
}

static void start_a_server(bool is_tls) {
  start_a_server_with_slots(is_tls, SLOTS);
}

static void let_silent_slots_yield_after(uint32_t ms) {
  g_server_config.silent_slot_yields_after_ms = ms;
}

static bool poll_the_server(void) {
  return sc_server_poll_is_busy(&g_server, g_now_ms);
}

static uint32_t in_use(void) { return sc_server_connections_in_use(&g_server); }

static uint32_t waiting(void) {
  return sc_server_connections_waiting(&g_server);
}

static fake_connection* connection(uint32_t client) {
  CHECK(client < g_net.connected);
  return &g_net.connections[client];
}

static void end_the_server(void) {
  for(uint32_t client = 0; client < g_net.connected; client++)
    connection(client)->is_broken = true;
  poll_the_server();
  CHECK(in_use() == 0);
  CHECK(waiting() == 0);
  for(uint32_t client = 0; client < g_net.connected; client++)
    CHECK(connection(client)->is_closed);
}

static uint32_t connect_a_client(void) {
  CHECK(g_net.connected < FAKE_CONNECTIONS_MAX);
  uint32_t client = g_net.connected++;
  fake_connection* new_connection = &g_net.connections[client];
  memset(new_connection, 0, sizeof *new_connection);
  new_connection->send_room = SEND_ROOM_UNLIMITED;
  return client;
}

static void client_sends(uint32_t client, const char* text) {
  push(&connection(client)->to_server, text, strlen(text));
}

static const char* what_the_client_got(uint32_t client) {
  static char got[ANSWER_BYTES];
  size_t length = pull(&connection(client)->to_client, got, sizeof got - 1);
  got[length] = '\0';
  return got;
}

static int tls_client_send(void* context, const unsigned char* bytes,
                           size_t n) {
  fake_connection* to = context;
  push(&to->to_server, bytes, n);
  return (int)n;
}

static int tls_client_receive(void* context, unsigned char* bytes, size_t n) {
  fake_connection* from = context;
  size_t taken = pull(&from->to_client, bytes, n);
  if(taken == 0 && from->is_closed) return 0;
  return taken == 0 ? MBEDTLS_ERR_SSL_WANT_READ : (int)taken;
}

static void start_a_tls_client_on(tls_client* tls, uint32_t client) {
  tls->client = client;
  mbedtls_ssl_init(&tls->ssl);
  CHECK(mbedtls_ssl_setup(&tls->ssl, &g_client_settings) == 0);
  mbedtls_ssl_set_bio(&tls->ssl, connection(client), tls_client_send,
                      tls_client_receive, NULL);
}

static void connect_a_tls_client(tls_client* tls) {
  start_a_tls_client_on(tls, connect_a_client());
}

static void end_the_tls_client(tls_client* tls) { mbedtls_ssl_free(&tls->ssl); }

static bool is_still_shaking_hands(int code) {
  return code == MBEDTLS_ERR_SSL_WANT_READ ||
         code == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static bool shake_hands(tls_client* tls) {
  for(uint32_t turn = 0; turn < TURNS_MAX; turn++) {
    int code = mbedtls_ssl_handshake(&tls->ssl);
    if(code == 0) return true;
    if(is_still_shaking_hands(code) == false) return false;
    poll_the_server();
  }
  return false;
}

static void tls_client_sends(tls_client* tls, const char* text) {
  size_t length = strlen(text);
  CHECK(mbedtls_ssl_write(&tls->ssl, (const unsigned char*)text, length) ==
        (int)length);
}

static const char* what_the_tls_client_got(tls_client* tls) {
  static char got[ANSWER_BYTES];
  size_t length = 0;
  for(;;) {
    int read = mbedtls_ssl_read(&tls->ssl, (unsigned char*)got + length,
                                sizeof got - 1 - length);
    if(read <= 0) break;
    length += (size_t)read;
  }
  got[length] = '\0';
  return got;
}

static void note_interest(void* context, sc_net_handle handle, bool wants_read,
                          bool wants_write) {
  interest_seen* seen = context;
  CHECK(handle < FAKE_CONNECTIONS_MAX);
  CHECK(seen->is_seen[handle] == false);
  seen->is_seen[handle] = true;
  seen->wants_read[handle] = wants_read;
  seen->wants_write[handle] = wants_write;
  seen->count++;
}

static interest_seen interest_now(void) {
  interest_seen seen;
  memset(&seen, 0, sizeof seen);
  sc_server_for_each_interest(&g_server, note_interest, &seen);
  return seen;
}

static void test_no_memory_for_a_session_keeps_the_waiter_queued(void) {
  CHECK(sc_tls_ssl_config_or_null() == NULL);
  start_a_server(true);
  tls_client browser;
  connect_a_tls_client(&browser);
  poll_the_server();
  CHECK(in_use() == 0);
  CHECK(waiting() == 1);
  g_now_ms += SC_SERVER_STREAM_LOOK_MS;
  CHECK(poll_the_server());
  CHECK(waiting() == 1);
  CHECK(connection(browser.client)->is_closed == false);
  CHECK(times_logged(SC_SERVER_SESSION_SHORTAGE_LOG) == 1);
  set_up_tls_once();
  poll_the_server();
  CHECK(in_use() == 1);
  CHECK(waiting() == 0);
  CHECK(shake_hands(&browser));
  tls_client_sends(&browser, "GET /after HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&browser), "served /after"));
  end_the_tls_client(&browser);
  end_the_server();
}

static void test_a_plain_request_is_answered_and_kept_alive(void) {
  start_a_server(false);
  uint32_t client = connect_a_client();
  client_sends(client, "GET /one HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  const char* got = what_the_client_got(client);
  CHECK(strncmp(got, "HTTP/1.1 200 ", strlen("HTTP/1.1 200 ")) == 0);
  CHECK(has(got, "Connection: keep-alive\r\n"));
  CHECK(has(got, "\r\n\r\nserved /one"));
  CHECK(connection(client)->flushes > 0);
  CHECK(in_use() == 1);
  g_now_ms += IDLE_CLOSE_MS - 1;
  client_sends(client, "GET /two HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(client), "served /two"));
  CHECK(connection(client)->is_closed == false);
  g_now_ms += IDLE_CLOSE_MS;
  poll_the_server();
  CHECK(connection(client)->is_closed);
  CHECK(connection(client)->is_closed_gracefully);
  CHECK(in_use() == 0);
  end_the_server();
}

static void test_each_requests_local_address_reaches_the_route(void) {
  start_a_server(false);
  uint32_t on_the_ap = connect_a_client();
  uint32_t on_the_station = connect_a_client();
  connection(on_the_ap)->local_ipv4_network_order =
    network_order(192, 168, 4, 1);
  connection(on_the_station)->local_ipv4_network_order =
    network_order(192, 0, 2, 7);
  client_sends(on_the_station, "GET /station HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(on_the_station), "served /station"));
  CHECK(g_local_address_the_route_saw == network_order(192, 0, 2, 7));
  client_sends(on_the_ap, "GET /ap HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(on_the_ap), "served /ap"));
  CHECK(g_local_address_the_route_saw == network_order(192, 168, 4, 1));
  end_the_server();
}

static void test_each_slot_keeps_its_own_buffers_across_polls(void) {
  start_a_server(false);
  uint32_t first = connect_a_client();
  uint32_t second = connect_a_client();
  connection(first)->send_room = BYTES_SENT_BEFORE_THE_PEER_STALLS;
  connection(second)->send_room = BYTES_SENT_BEFORE_THE_PEER_STALLS;
  client_sends(first,
               "GET /first HTTP/1.1\r\nHost: x\r\n\r\n"
               "GET /first-again HTTP/1.1\r\nHost: x\r\n\r\n");
  client_sends(second,
               "GET /second HTTP/1.1\r\nHost: x\r\n\r\n"
               "GET /second-again HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(sc_conn_has_output(&g_slots[0].http));
  CHECK(sc_conn_has_output(&g_slots[1].http));
  connection(first)->send_room = SEND_ROOM_UNLIMITED;
  connection(second)->send_room = SEND_ROOM_UNLIMITED;
  poll_the_server();
  poll_the_server();
  char got_first[ANSWER_BYTES];
  snprintf(got_first, sizeof got_first, "%s", what_the_client_got(first));
  const char* got_second = what_the_client_got(second);
  CHECK(has(got_first, "\r\n\r\nserved /firstHTTP/1.1 200 "));
  CHECK(has(got_first, "\r\n\r\nserved /first-again"));
  CHECK(has(got_first, "second") == false);
  CHECK(has(got_second, "\r\n\r\nserved /secondHTTP/1.1 200 "));
  CHECK(has(got_second, "\r\n\r\nserved /second-again"));
  CHECK(has(got_second, "first") == false);
  end_the_server();
}

static void test_a_silent_preconnect_does_not_hold_up_a_waiting_request(void) {
  start_a_server_with_slots(false, 1);
  uint32_t busy = connect_a_client();
  client_sends(busy, "GET /busy HTTP/1.1\r\n");
  poll_the_server();
  CHECK(in_use() == 1);
  uint32_t silent = connect_a_client();
  uint32_t asking = connect_a_client();
  client_sends(asking,
               "GET /asking HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
  poll_the_server();
  CHECK(waiting() == 2);
  client_sends(busy, "Host: x\r\nConnection: close\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(busy), "served /busy"));
  CHECK(connection(busy)->is_closed);
  poll_the_server();
  CHECK(has(what_the_client_got(asking), "served /asking"));
  CHECK(connection(asking)->is_closed);
  CHECK(connection(silent)->is_closed == false);
  CHECK(waiting() == 1);
  client_sends(silent,
               "GET /late HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(silent), "served /late"));
  end_the_server();
}

static void test_a_silent_preconnect_in_the_only_slot_yields_it_to_a_request(
  void) {
  start_a_server_with_slots(false, 1);
  let_silent_slots_yield_after(SILENT_SLOTS_YIELD_AT_ONCE_MS);
  uint32_t preconnect = connect_a_client();
  poll_the_server();
  CHECK(in_use() == 1);
  uint32_t asking = connect_a_client();
  client_sends(asking, "GET /asking HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(connection(preconnect)->is_closed);
  CHECK(connection(preconnect)->is_closed_gracefully);
  CHECK(has(what_the_client_got(asking), "served /asking"));
  CHECK(waiting() == 0);
  end_the_server();
}

static void test_a_tls_request_is_answered_after_the_handshake(void) {
  set_up_tls_once();
  start_a_server(true);
  tls_client browser;
  connect_a_tls_client(&browser);
  CHECK(shake_hands(&browser));
  tls_client_sends(&browser, "GET /secure HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  const char* got = what_the_tls_client_got(&browser);
  CHECK(strncmp(got, "HTTP/1.1 200 ", strlen("HTTP/1.1 200 ")) == 0);
  CHECK(has(got, "Connection: keep-alive\r\n"));
  CHECK(has(got, "\r\n\r\nserved /secure"));
  tls_client_sends(&browser, "GET /again HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&browser), "served /again"));
  CHECK(in_use() == 1);
  CHECK(connection(browser.client)->is_closed == false);
  end_the_tls_client(&browser);
  end_the_server();
}

static bool g_is_drain_urgent;

static bool is_the_fake_drain_urgent(void* context) {
  (void)context;
  return g_is_drain_urgent;
}

static void test_a_full_handshake_waits_while_the_data_drain_is_urgent(void) {
  set_up_tls_once();
  start_a_server(true);
  sc_server_hold_full_handshakes_while(&g_server, is_the_fake_drain_urgent,
                                       NULL);
  g_is_drain_urgent = true;
  tls_client browser;
  connect_a_tls_client(&browser);
  CHECK(shake_hands(&browser) == false);
  CHECK(in_use() == 1);
  g_is_drain_urgent = false;
  CHECK(shake_hands(&browser));
  tls_client_sends(&browser, "GET /secure HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&browser), "served /secure"));
  end_the_tls_client(&browser);
  end_the_server();
}

static void
test_plain_http_on_a_tls_listener_gets_a_302_to_https_same_host_and_port(void) {
  set_up_tls_once();
  start_a_server(true);
  uint32_t client = connect_a_client();
  poll_the_server();
  CHECK(in_use() == 1);
  g_now_ms += SC_SERVER_IDLE_LOOK_MS;
  poll_the_server();
  CHECK(unread(&connection(client)->to_client) == 0);
  client_sends(client,
               "GET /index.html?x=1 HTTP/1.1\r\n"
               "Host: scanner.local:443\r\n\r\n");
  poll_the_server();
  const char* got = what_the_client_got(client);
  CHECK(strncmp(got, "HTTP/1.1 302 ", strlen("HTTP/1.1 302 ")) == 0);
  CHECK(has(got, "Location: https://scanner.local:443/index.html?x=1\r\n"));
  CHECK(has(got, "Connection: close\r\n"));
  CHECK(connection(client)->is_closed);
  CHECK(connection(client)->is_closed_gracefully);
  CHECK(in_use() == 0);
  uint32_t at_once = connect_a_client();
  client_sends(at_once, "GET / HTTP/1.1\r\nHost: scanner.local:443\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(at_once),
            "Location: https://scanner.local:443/\r\n"));
  CHECK(connection(at_once)->is_closed);
  end_the_server();
}

static void test_six_connections_at_once_on_four_slots_are_all_served_in_order(
  void) {
  set_up_tls_once();
  start_a_server(true);
  tls_client browser[BROWSER_CONNECTIONS_AT_ONCE];
  bool is_shaken[BROWSER_CONNECTIONS_AT_ONCE] = {false};
  bool is_asked[BROWSER_CONNECTIONS_AT_ONCE] = {false};
  bool is_answered[BROWSER_CONNECTIONS_AT_ONCE] = {false};
  uint32_t answered = 0;
  for(uint32_t index = 0; index < BROWSER_CONNECTIONS_AT_ONCE; index++)
    connect_a_tls_client(&browser[index]);
  for(uint32_t turn = 0;
      turn < TURNS_MAX && answered < BROWSER_CONNECTIONS_AT_ONCE; turn++) {
    for(uint32_t index = 0; index < BROWSER_CONNECTIONS_AT_ONCE; index++) {
      CHECK(connection(browser[index].client)->is_closed == false ||
            is_answered[index]);
      if(is_answered[index] || connection(browser[index].client)->is_closed)
        continue;
      if(is_shaken[index] == false) {
        int code = mbedtls_ssl_handshake(&browser[index].ssl);
        CHECK(code == 0 || is_still_shaking_hands(code));
        is_shaken[index] = code == 0;
        continue;
      }
      if(is_asked[index] == false) {
        char request[REQUEST_PATH_BYTES +
                     sizeof "GET / HTTP/1.1\r\nHost: x\r\n\r\n"];
        snprintf(request, sizeof request, "GET /%u HTTP/1.1\r\nHost: x\r\n\r\n",
                 (unsigned)index);
        tls_client_sends(&browser[index], request);
        is_asked[index] = true;
        continue;
      }
      const char* got = what_the_tls_client_got(&browser[index]);
      if(has(got, "HTTP/1.1 200 ") == false) continue;
      char served[REQUEST_PATH_BYTES];
      snprintf(served, sizeof served, "served /%u", (unsigned)index);
      CHECK(has(got, served));
      is_answered[index] = true;
      answered++;
    }
    poll_the_server();
    CHECK(in_use() <= SLOTS);
    g_now_ms += BROWSER_TURN_MS;
  }
  CHECK(answered == BROWSER_CONNECTIONS_AT_ONCE);
  for(uint32_t index = 1; index < BROWSER_CONNECTIONS_AT_ONCE; index++) {
    CHECK(connection(browser[index - 1].client)->first_send <
          connection(browser[index].client)->first_send);
  }
  for(uint32_t index = 0; index < BROWSER_CONNECTIONS_AT_ONCE; index++)
    end_the_tls_client(&browser[index]);
  end_the_server();
}

static void
test_a_tls_connection_before_its_first_request_is_not_evicted_for_a_silent_waiter(
  void) {
  set_up_tls_once();
  start_a_server(true);
  tls_client shaken[SLOTS];
  for(uint32_t index = 0; index < SLOTS; index++) {
    connect_a_tls_client(&shaken[index]);
    CHECK(shake_hands(&shaken[index]));
  }
  uint32_t waiter = connect_a_client();
  for(uint32_t look = 0; look < BROWSER_CONNECTIONS_AT_ONCE; look++) {
    g_now_ms += BROWSER_TURN_MS;
    poll_the_server();
  }
  for(uint32_t index = 0; index < SLOTS; index++)
    CHECK(connection(shaken[index].client)->is_closed == false);
  CHECK(waiting() == 1);
  tls_client_sends(&shaken[1], "GET /first HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&shaken[1]), "served /first"));
  CHECK(waiting() == 1);
  poll_the_server();
  CHECK(connection(shaken[1].client)->is_closed);
  CHECK(connection(shaken[1].client)->is_closed_gracefully);
  CHECK(connection(shaken[0].client)->is_closed == false);
  CHECK(connection(waiter)->is_closed == false);
  CHECK(waiting() == 0);
  for(uint32_t index = 0; index < SLOTS; index++)
    end_the_tls_client(&shaken[index]);
  end_the_server();
}

static void
test_a_plain_connection_admitted_in_the_same_pass_is_not_evicted_for_a_silent_waiter(
  void) {
  start_a_server(false);
  for(uint32_t index = 0; index + 1 < SLOTS; index++)
    client_sends(connect_a_client(), "GET /slow HTTP/1.1\r\n");
  uint32_t first_silent = connect_a_client();
  uint32_t second_silent = connect_a_client();
  poll_the_server();
  CHECK(connection(first_silent)->is_closed == false);
  CHECK(connection(second_silent)->is_closed == false);
  CHECK(in_use() == SLOTS);
  CHECK(waiting() == 1);
  client_sends(first_silent, "GET /late HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(first_silent), "served /late"));
  end_the_server();
}

static void test_a_waiter_with_bytes_takes_a_silent_plain_slot_at_once(void) {
  start_a_server(false);
  let_silent_slots_yield_after(SILENT_SLOTS_YIELD_AT_ONCE_MS);
  uint32_t silent[SLOTS];
  for(uint32_t index = 0; index < SLOTS; index++)
    silent[index] = connect_a_client();
  poll_the_server();
  CHECK(in_use() == SLOTS);
  uint32_t also_silent = connect_a_client();
  poll_the_server();
  CHECK(waiting() == 1);
  for(uint32_t index = 0; index < SLOTS; index++)
    CHECK(connection(silent[index])->is_closed == false);
  uint32_t asking = connect_a_client();
  client_sends(asking, "GET /asking HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(connection(silent[0])->is_closed);
  CHECK(connection(silent[0])->is_closed_gracefully);
  for(uint32_t index = 1; index < SLOTS; index++)
    CHECK(connection(silent[index])->is_closed == false);
  CHECK(has(what_the_client_got(asking), "served /asking"));
  CHECK(connection(also_silent)->is_closed == false);
  CHECK(waiting() == 1);
  end_the_server();
}

static void
test_a_silent_tls_slot_yields_only_after_its_bound_since_the_handshake(void) {
  set_up_tls_once();
  start_a_server(true);
  tls_client shaken[SLOTS];
  for(uint32_t index = 0; index < SLOTS; index++)
    connect_a_tls_client(&shaken[index]);
  poll_the_server();
  CHECK(in_use() == SLOTS);
  g_now_ms += HANDSHAKE_DONE_AFTER_ADMISSION_MS;
  uint32_t handshake_done_ms = g_now_ms;
  for(uint32_t index = 0; index < SLOTS; index++)
    CHECK(shake_hands(&shaken[index]));
  tls_client_sends(&shaken[0], "GET /half HTTP/1.1\r\n");
  tls_client asking;
  connect_a_tls_client(&asking);
  CHECK(is_still_shaking_hands(mbedtls_ssl_handshake(&asking.ssl)));
  g_now_ms = handshake_done_ms + SC_APP_SILENT_CONNECTION_YIELDS_AFTER_MS - 1;
  poll_the_server();
  for(uint32_t index = 0; index < SLOTS; index++)
    CHECK(connection(shaken[index].client)->is_closed == false);
  CHECK(waiting() == 1);
  g_now_ms++;
  poll_the_server();
  CHECK(connection(shaken[0].client)->is_closed == false);
  CHECK(connection(shaken[1].client)->is_closed);
  CHECK(connection(shaken[1].client)->is_closed_gracefully);
  CHECK(connection(shaken[2].client)->is_closed == false);
  CHECK(connection(shaken[3].client)->is_closed == false);
  CHECK(waiting() == 0);
  CHECK(shake_hands(&asking));
  tls_client_sends(&asking, "GET /asking HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&asking), "served /asking"));
  for(uint32_t index = 0; index < SLOTS; index++)
    end_the_tls_client(&shaken[index]);
  end_the_tls_client(&asking);
  end_the_server();
}

static void test_a_slot_that_sent_part_of_a_request_never_yields(void) {
  start_a_server(false);
  let_silent_slots_yield_after(SILENT_SLOTS_YIELD_AT_ONCE_MS);
  uint32_t half[SLOTS];
  for(uint32_t index = 0; index < SLOTS; index++) {
    half[index] = connect_a_client();
    client_sends(half[index], "GET /half HTTP/1.1\r\n");
  }
  poll_the_server();
  CHECK(in_use() == SLOTS);
  uint32_t asking = connect_a_client();
  client_sends(asking, "GET /asking HTTP/1.1\r\nHost: x\r\n\r\n");
  for(uint32_t look = 0; look < IDLE_LOOKS_SHORT_OF_THE_IDLE_CLOSE; look++) {
    g_now_ms += SC_SERVER_IDLE_LOOK_MS;
    poll_the_server();
  }
  for(uint32_t index = 0; index < SLOTS; index++)
    CHECK(connection(half[index])->is_closed == false);
  CHECK(waiting() == 1);
  client_sends(half[0], "Host: x\r\nConnection: close\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(half[0]), "served /half"));
  CHECK(connection(half[0])->is_closed);
  poll_the_server();
  CHECK(has(what_the_client_got(asking), "served /asking"));
  end_the_server();
}

static void test_an_idle_keep_alive_slot_is_evicted_for_a_waiter(void) {
  start_a_server(false);
  uint32_t kept[SLOTS];
  for(uint32_t index = 0; index < SLOTS; index++) {
    kept[index] = connect_a_client();
    client_sends(kept[index], "GET /first HTTP/1.1\r\nHost: x\r\n\r\n");
  }
  poll_the_server();
  for(uint32_t index = 0; index < SLOTS; index++)
    CHECK(has(what_the_client_got(kept[index]), "served /first"));
  client_sends(kept[0], "GET /half HTTP/1.1\r\n");
  poll_the_server();
  client_sends(kept[1], "GET /late HTTP/1.1\r\nHost: x\r\n\r\n");
  uint32_t newcomer = connect_a_client();
  client_sends(newcomer, "GET /new HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(connection(kept[0])->is_closed == false);
  CHECK(connection(kept[1])->is_closed == false);
  CHECK(connection(kept[2])->is_closed);
  CHECK(connection(kept[2])->is_closed_gracefully);
  CHECK(connection(kept[3])->is_closed == false);
  CHECK(has(what_the_client_got(kept[1]), "served /late"));
  CHECK(has(what_the_client_got(newcomer), "served /new"));
  CHECK(in_use() == SLOTS);
  CHECK(waiting() == 0);
  end_the_server();
}

static void test_a_full_waiting_list_closes_the_newcomer(void) {
  start_a_server(false);
  uint32_t busy[SLOTS];
  for(uint32_t index = 0; index < SLOTS; index++) {
    busy[index] = connect_a_client();
    client_sends(busy[index], "GET /slow HTTP/1.1\r\n");
  }
  poll_the_server();
  CHECK(in_use() == SLOTS);
  uint32_t waiter[WAITING];
  for(uint32_t index = 0; index < WAITING; index++) {
    waiter[index] = connect_a_client();
    client_sends(waiter[index], "GET /waited HTTP/1.1\r\nHost: x\r\n\r\n");
  }
  CHECK(poll_the_server());
  CHECK(waiting() == WAITING);
  uint32_t newcomer = connect_a_client();
  poll_the_server();
  CHECK(connection(newcomer)->is_closed);
  CHECK(connection(newcomer)->is_closed_gracefully == false);
  CHECK(waiting() == WAITING);
  for(uint32_t index = 0; index < WAITING; index++)
    CHECK(connection(waiter[index])->is_closed == false);
  connection(busy[0])->has_the_client_left = true;
  poll_the_server();
  CHECK(connection(busy[0])->is_closed);
  poll_the_server();
  CHECK(has(what_the_client_got(waiter[0]), "served /waited"));
  CHECK(unread(&connection(waiter[1])->to_client) == 0);
  CHECK(waiting() == WAITING - 1);
  end_the_server();
}

static void test_a_silent_connection_is_closed_at_10000_ms_and_not_before(
  void) {
  set_up_tls_once();
  start_a_server(true);
  uint32_t silent = connect_a_client();
  poll_the_server();
  CHECK(in_use() == 1);
  g_now_ms = START_MS + SC_SERVER_FIRST_BYTE_AND_HANDSHAKE_MAX_MS - 1;
  poll_the_server();
  CHECK(connection(silent)->is_closed == false);
  g_now_ms++;
  poll_the_server();
  CHECK(connection(silent)->is_closed);
  CHECK(connection(silent)->is_closed_gracefully == false);
  CHECK(in_use() == 0);
  tls_client stalled;
  connect_a_tls_client(&stalled);
  CHECK(is_still_shaking_hands(mbedtls_ssl_handshake(&stalled.ssl)));
  uint32_t taken_ms = g_now_ms;
  poll_the_server();
  CHECK(unread(&connection(stalled.client)->to_client) > 0);
  g_now_ms = taken_ms + SC_SERVER_FIRST_BYTE_AND_HANDSHAKE_MAX_MS - 1;
  poll_the_server();
  CHECK(connection(stalled.client)->is_closed == false);
  g_now_ms++;
  poll_the_server();
  CHECK(connection(stalled.client)->is_closed);
  CHECK(connection(stalled.client)->is_closed_gracefully == false);
  CHECK(in_use() == 0);
  end_the_tls_client(&stalled);
  end_the_server();
}

static void test_drop_handshakes_keeps_established_connections_and_streams(
  void) {
  set_up_tls_once();
  start_a_server(true);
  tls_client kept;
  connect_a_tls_client(&kept);
  CHECK(shake_hands(&kept));
  tls_client_sends(&kept, "GET /kept HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&kept), "served /kept"));
  tls_client stream;
  connect_a_tls_client(&stream);
  CHECK(shake_hands(&stream));
  tls_client_sends(&stream, "GET " EVENTS_PATH " HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&stream), "text/event-stream"));
  CHECK(connection(stream.client)->unacknowledged_timeout_ms ==
        sc_api_alive_ms(&g_api) / SC_API_HEARTBEATS_PER_ALIVE);
  tls_client shaking;
  connect_a_tls_client(&shaking);
  CHECK(is_still_shaking_hands(mbedtls_ssl_handshake(&shaking.ssl)));
  poll_the_server();
  uint32_t undecided = connect_a_client();
  poll_the_server();
  CHECK(in_use() == 4);
  sc_tls_names names = the_scanners_names();
  names.ipv4_network_order[names.ipv4_count++] = network_order(203, 0, 113, 5);
  CHECK(sc_tls_recertify_if_the_names_changed(&names) ==
        SC_TLS_CERTIFICATE_REMADE);
  sc_server_drop_handshakes(&g_server);
  CHECK(connection(shaking.client)->is_closed);
  CHECK(connection(shaking.client)->is_closed_gracefully == false);
  CHECK(connection(kept.client)->is_closed == false);
  CHECK(connection(stream.client)->is_closed == false);
  CHECK(connection(undecided)->is_closed == false);
  CHECK(in_use() == 3);
  tls_client_sends(&kept, "GET /still HTTP/1.1\r\nHost: x\r\n\r\n");
  sc_events_queue(&g_events);
  poll_the_server();
  CHECK(has(what_the_tls_client_got(&kept), "served /still"));
  CHECK(strlen(what_the_tls_client_got(&stream)) > 0);
  CHECK(connection(stream.client)->is_closed == false);
  tls_client late;
  start_a_tls_client_on(&late, undecided);
  CHECK(shake_hands(&late));
  end_the_tls_client(&kept);
  end_the_tls_client(&stream);
  end_the_tls_client(&shaking);
  end_the_tls_client(&late);
  end_the_server();
}

static void test_a_broken_connection_frees_its_slot(void) {
  start_a_server(false);
  uint32_t answered = connect_a_client();
  client_sends(answered, "GET /a HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(answered), "served /a"));
  connection(answered)->is_broken = true;
  poll_the_server();
  CHECK(connection(answered)->is_closed);
  CHECK(connection(answered)->is_closed_gracefully == false);
  CHECK(in_use() == 0);
  uint32_t mid_answer = connect_a_client();
  connection(mid_answer)->send_room = 0;
  client_sends(mid_answer, "GET /b HTTP/1.1\r\nHost: x\r\n\r\n");
  CHECK(poll_the_server());
  CHECK(in_use() == 1);
  connection(mid_answer)->is_broken = true;
  poll_the_server();
  CHECK(connection(mid_answer)->is_closed);
  CHECK(connection(mid_answer)->is_closed_gracefully == false);
  CHECK(in_use() == 0);
  uint32_t gone = connect_a_client();
  poll_the_server();
  connection(gone)->has_the_client_left = true;
  poll_the_server();
  CHECK(connection(gone)->is_closed);
  CHECK(connection(gone)->is_closed_gracefully);
  CHECK(in_use() == 0);
  end_the_server();
}

static void test_interest_and_next_look_follow_streams_and_pending_tls_bytes(
  void) {
  set_up_tls_once();
  start_a_server(true);
  CHECK(sc_server_ms_until_next_look(&g_server) == SC_SERVER_IDLE_LOOK_MS);
  CHECK(interest_now().count == 0);
  tls_client idle;
  connect_a_tls_client(&idle);
  CHECK(poll_the_server());
  interest_seen seen = interest_now();
  CHECK(seen.count == 1);
  CHECK(seen.wants_read[idle.client] && seen.wants_write[idle.client] == false);
  CHECK(shake_hands(&idle));
  tls_client_sends(&idle, "GET /idle HTTP/1.1\r\nHost: x\r\n\r\n");
  CHECK(poll_the_server() == false);
  CHECK(has(what_the_tls_client_got(&idle), "served /idle"));
  seen = interest_now();
  CHECK(seen.wants_read[idle.client] && seen.wants_write[idle.client] == false);
  CHECK(sc_server_ms_until_next_look(&g_server) == SC_SERVER_IDLE_LOOK_MS);
  tls_client stream;
  connect_a_tls_client(&stream);
  CHECK(shake_hands(&stream));
  static char pipelined[PLAINTEXT_BEYOND_ONE_CONNECTION_READ + 1];
  int head = snprintf(pipelined, sizeof pipelined,
                      "GET " EVENTS_PATH " HTTP/1.1\r\nHost: x\r\n\r\n");
  CHECK(head > 0);
  memset(pipelined + head, PIPELINED_FILLER,
         sizeof pipelined - 1 - (size_t)head);
  tls_client_sends(&stream, pipelined);
  CHECK(poll_the_server());
  CHECK(sc_server_ms_until_next_look(&g_server) == SC_SERVER_LOOK_AT_ONCE_MS);
  CHECK(poll_the_server());
  CHECK(sc_server_ms_until_next_look(&g_server) == SC_SERVER_STREAM_LOOK_MS);
  CHECK(has(what_the_tls_client_got(&stream), "text/event-stream"));
  seen = interest_now();
  CHECK(seen.wants_read[stream.client]);
  tls_client blocked;
  connect_a_tls_client(&blocked);
  CHECK(shake_hands(&blocked));
  connection(blocked.client)->send_room = 0;
  tls_client_sends(&blocked, "GET /blocked HTTP/1.1\r\nHost: x\r\n\r\n");
  CHECK(poll_the_server());
  seen = interest_now();
  CHECK(seen.count == 3);
  CHECK(seen.wants_read[blocked.client] == false);
  CHECK(seen.wants_write[blocked.client]);
  end_the_tls_client(&idle);
  end_the_tls_client(&stream);
  end_the_tls_client(&blocked);
  end_the_server();
}

static uint32_t answer_a_closing_request_on_a_net_that_lingers(void) {
  g_server_config.net = &g_fake_net_that_lingers;
  uint32_t client = connect_a_client();
  client_sends(client, "GET /bye HTTP/1.1\r\nConnection: close\r\n\r\n");
  poll_the_server();
  CHECK(has(what_the_client_got(client), "served /bye"));
  CHECK(connection(client)->has_stopped_sending);
  CHECK(connection(client)->is_closed == false);
  CHECK(in_use() == 0);
  return client;
}

static void test_a_graceful_close_reads_on_until_the_peer_stops_sending(void) {
  start_a_server(false);
  uint32_t client = answer_a_closing_request_on_a_net_that_lingers();
  interest_seen seen = interest_now();
  CHECK(seen.wants_read[client]);
  client_sends(client, "the rest of a body the server never wanted");
  g_now_ms += SC_SERVER_LINGER_AFTER_A_GRACEFUL_CLOSE_MS - 1;
  poll_the_server();
  CHECK(unread(&connection(client)->to_server) == 0);
  CHECK(connection(client)->is_closed == false);
  connection(client)->has_the_client_left = true;
  poll_the_server();
  CHECK(connection(client)->is_closed);
  CHECK(connection(client)->is_closed_gracefully);
  end_the_server();
}

static void test_a_peer_that_keeps_its_side_open_is_closed_after_the_linger(
  void) {
  start_a_server(false);
  uint32_t client = answer_a_closing_request_on_a_net_that_lingers();
  g_now_ms += SC_SERVER_LINGER_AFTER_A_GRACEFUL_CLOSE_MS - 1;
  poll_the_server();
  CHECK(connection(client)->is_closed == false);
  g_now_ms += 1;
  poll_the_server();
  CHECK(connection(client)->is_closed);
  end_the_server();
}

static void test_a_lingering_slot_gives_way_to_a_new_connection(void) {
  start_a_server_with_slots(false, 1);
  uint32_t lingering = answer_a_closing_request_on_a_net_that_lingers();
  uint32_t next = connect_a_client();
  client_sends(next, "GET /next HTTP/1.1\r\nHost: x\r\n\r\n");
  poll_the_server();
  CHECK(connection(lingering)->is_closed);
  CHECK(has(what_the_client_got(next), "served /next"));
  end_the_server();
}

int main(void) {
  seed_the_client_random_bits();
  configure_the_tls_clients();
  start_the_api();
  test_no_memory_for_a_session_keeps_the_waiter_queued();
  test_a_plain_request_is_answered_and_kept_alive();
  test_a_graceful_close_reads_on_until_the_peer_stops_sending();
  test_a_peer_that_keeps_its_side_open_is_closed_after_the_linger();
  test_a_lingering_slot_gives_way_to_a_new_connection();
  test_each_requests_local_address_reaches_the_route();
  test_each_slot_keeps_its_own_buffers_across_polls();
  test_a_silent_preconnect_does_not_hold_up_a_waiting_request();
  test_a_silent_preconnect_in_the_only_slot_yields_it_to_a_request();
  test_a_tls_request_is_answered_after_the_handshake();
  test_a_full_handshake_waits_while_the_data_drain_is_urgent();
  test_plain_http_on_a_tls_listener_gets_a_302_to_https_same_host_and_port();
  test_six_connections_at_once_on_four_slots_are_all_served_in_order();
  test_a_tls_connection_before_its_first_request_is_not_evicted_for_a_silent_waiter();
  test_a_plain_connection_admitted_in_the_same_pass_is_not_evicted_for_a_silent_waiter();
  test_a_waiter_with_bytes_takes_a_silent_plain_slot_at_once();
  test_a_silent_tls_slot_yields_only_after_its_bound_since_the_handshake();
  test_a_slot_that_sent_part_of_a_request_never_yields();
  test_an_idle_keep_alive_slot_is_evicted_for_a_waiter();
  test_a_full_waiting_list_closes_the_newcomer();
  test_a_silent_connection_is_closed_at_10000_ms_and_not_before();
  test_drop_handshakes_keeps_established_connections_and_streams();
  test_a_broken_connection_frees_its_slot();
  test_interest_and_next_look_follow_streams_and_pending_tls_bytes();
  stop_the_api();
  mbedtls_ssl_config_free(&g_client_settings);
  mbedtls_ctr_drbg_free(&g_random);
  mbedtls_entropy_free(&g_entropy);
  return TEST_DONE();
}
