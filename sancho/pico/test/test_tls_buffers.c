/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sc_platform.h"
#include "sc_tls.h"
#include "test/ftest.h"

#define PIPE_BYTES (256 * 1024)
#define RECORD_MAX_BYTES 16384
#define SERVER_READ_BYTES 1024
#define SERVER_WRITE_BYTES 4096
#define STEPS_MAX 100000
#define NEVER_FULL SIZE_MAX
#define SERVER_HEAP_AT_REST_MAX_BYTES 2400
#define ALERT_RECORD 21
#define TLS_1_2_MAJOR 3
#define TLS_1_2_MINOR 3

typedef struct block_head {
  size_t bytes;
  size_t is_the_servers;
} block_head;

static bool g_is_server_running;
static bool g_is_server_out_of_memory;
static size_t g_server_bytes_held;
static size_t g_server_bytes_held_at_most;

void* __real_malloc(size_t bytes);
void __real_free(void* block);
void* __wrap_malloc(size_t bytes);
void* __wrap_calloc(size_t count, size_t bytes);
void __wrap_free(void* block);

void* __wrap_malloc(size_t bytes) {
  if(g_is_server_running && g_is_server_out_of_memory) return NULL;
  block_head* head = __real_malloc(sizeof *head + bytes);
  if(head == NULL) return NULL;
  head->bytes = bytes;
  head->is_the_servers = g_is_server_running;
  if(g_is_server_running) g_server_bytes_held += bytes;
  if(g_server_bytes_held > g_server_bytes_held_at_most)
    g_server_bytes_held_at_most = g_server_bytes_held;
  return head + 1;
}

void* __wrap_calloc(size_t count, size_t bytes) {
  void* block = __wrap_malloc(count * bytes);
  if(block != NULL) memset(block, 0, count * bytes);
  return block;
}

void __wrap_free(void* block) {
  if(block == NULL) return;
  block_head* head = (block_head*)block - 1;
  if(head->is_the_servers) g_server_bytes_held -= head->bytes;
  __real_free(head);
}

int mbedtls_hardware_poll(void* data, unsigned char* output, size_t length,
                          size_t* written);

int mbedtls_hardware_poll(void* data, unsigned char* output, size_t length,
                          size_t* written) {
  static uint32_t state = 0x9e3779b9u;
  (void)data;
  for(size_t at = 0; at < length; at++) {
    state = state * 1664525u + 1013904223u;
    output[at] = (uint8_t)(state >> 24);
  }
  *written = length;
  return 0;
}

typedef struct pipe {
  uint8_t bytes[PIPE_BYTES];
  size_t read_at;
  size_t written;
  size_t room;
  size_t most_per_read;
  size_t still_on_the_way;
} pipe;

static pipe g_to_server;
static pipe g_to_client;

static void empty(pipe* line) {
  line->read_at = 0;
  line->written = 0;
  line->room = NEVER_FULL;
  line->most_per_read = PIPE_BYTES;
  line->still_on_the_way = 0;
}

static size_t push(pipe* line, const uint8_t* bytes, size_t n) {
  if(line->read_at == line->written) line->read_at = line->written = 0;
  size_t taken = n < line->room ? n : line->room;
  CHECK(line->written + taken <= sizeof line->bytes);
  memcpy(line->bytes + line->written, bytes, taken);
  line->written += taken;
  if(line->room != NEVER_FULL) line->room -= taken;
  return taken;
}

static size_t pull(pipe* line, uint8_t* bytes, size_t n) {
  size_t waiting = line->written - line->read_at - line->still_on_the_way;
  size_t taken = n < waiting ? n : waiting;
  if(taken > line->most_per_read) taken = line->most_per_read;
  memcpy(bytes, line->bytes + line->read_at, taken);
  line->read_at += taken;
  return taken;
}

static int32_t server_send(void* context, const uint8_t* bytes, size_t n) {
  (void)context;
  size_t taken = push(&g_to_client, bytes, n);
  return taken == 0 ? SC_TLS_AGAIN : (int32_t)taken;
}

static int32_t server_receive(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  size_t taken = pull(&g_to_server, bytes, n);
  return taken == 0 ? SC_TLS_AGAIN : (int32_t)taken;
}

static int client_send(void* context, const unsigned char* bytes, size_t n) {
  (void)context;
  return (int)push(&g_to_server, bytes, n);
}

static int client_receive(void* context, unsigned char* bytes, size_t n) {
  (void)context;
  size_t taken = pull(&g_to_client, bytes, n);
  return taken == 0 ? MBEDTLS_ERR_SSL_WANT_READ : (int)taken;
}

static uint32_t no_clock(void* context) {
  (void)context;
  return 0;
}

static void drop_the_line(void* context, const char* line) {
  (void)context;
  (void)line;
}

static int32_t store_nothing(void* context, const char* name, const char* bytes,
                             size_t n) {
  (void)context;
  (void)name;
  (void)bytes;
  (void)n;
  return 0;
}

static const char* find_no_record(void* context, const char* name,
                                  size_t* length) {
  (void)context;
  (void)name;
  *length = 0;
  return NULL;
}

static const sc_platform PLATFORM = {
  .now_ms = no_clock,
  .log = drop_the_line,
  .store_write_atomically = store_nothing,
  .borrow_record_or_null = find_no_record,
};

static const int CHACHA_ONLY[] = {
  MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, 0};
static const int AES_GCM_ONLY[] = {
  MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, 0};

static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_random;
static mbedtls_ssl_config g_client_config;
static mbedtls_ssl_context g_client;
static sc_tls_session g_server;
static uint8_t g_sent[RECORD_MAX_BYTES];
static uint8_t g_got[RECORD_MAX_BYTES];

static void start_the_server(void) {
  sc_tls_config config;
  sc_tls_names names;
  memset(&config, 0, sizeof config);
  memset(&names, 0, sizeof names);
  config.platform = &PLATFORM;
  config.certificate_day_since_1970 = 20000;
  strcpy(names.dns[0], "scanner.local");
  names.dns_count = 1;
  CHECK(sc_tls_init(&config, &names) == 0);
}

static void start_the_client(const int* suites) {
  mbedtls_ssl_config_init(&g_client_config);
  CHECK(mbedtls_ssl_config_defaults(&g_client_config, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) == 0);
  mbedtls_ssl_conf_rng(&g_client_config, mbedtls_ctr_drbg_random, &g_random);
  mbedtls_ssl_conf_authmode(&g_client_config, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_ciphersuites(&g_client_config, suites);
  mbedtls_ssl_init(&g_client);
  CHECK(mbedtls_ssl_setup(&g_client, &g_client_config) == 0);
  mbedtls_ssl_set_bio(&g_client, NULL, client_send, client_receive, NULL);
}

static int32_t server_shakes(void) {
  bool wants_write = false;
  g_is_server_running = true;
  int32_t code = sc_tls_session_handshake(&g_server, false, &wants_write);
  g_is_server_running = false;
  return code;
}

static int32_t server_reads(uint8_t* bytes, size_t n) {
  bool wants_write = false;
  g_is_server_running = true;
  int32_t got = sc_tls_session_read(&g_server, (char*)bytes, n, &wants_write);
  g_is_server_running = false;
  return got;
}

static void server_rests(void) {
  g_is_server_running = true;
  sc_tls_session_rest(&g_server);
  g_is_server_running = false;
}

static int32_t server_writes(const uint8_t* bytes, size_t n) {
  bool wants_write = false;
  g_is_server_running = true;
  int32_t sent =
    sc_tls_session_write(&g_server, (const char*)bytes, n, &wants_write);
  g_is_server_running = false;
  return sent;
}

static void connect_with(const int* suites) {
  static const sc_tls_bio bio = {server_send, server_receive, NULL};
  empty(&g_to_server);
  empty(&g_to_client);
  start_the_client(suites);
  g_is_server_running = true;
  CHECK(sc_tls_session_start(&g_server, &bio) == 0);
  g_is_server_running = false;
  int32_t server = SC_TLS_AGAIN;
  int client = MBEDTLS_ERR_SSL_WANT_READ;
  for(uint32_t step = 0; step < STEPS_MAX && (server != 0 || client != 0);
      step++) {
    if(client != 0) client = mbedtls_ssl_handshake(&g_client);
    if(server != 0) server = server_shakes();
    CHECK(server == 0 || server == SC_TLS_AGAIN);
  }
  CHECK(server == 0 && client == 0);
}

static void hang_up(void) {
  g_is_server_running = true;
  sc_tls_session_end(&g_server, false);
  g_is_server_running = false;
  mbedtls_ssl_free(&g_client);
  mbedtls_ssl_config_free(&g_client_config);
  CHECK(g_server_bytes_held == 0);
}

static void fill(uint8_t* bytes, size_t n, uint32_t seed) {
  for(size_t at = 0; at < n; at++)
    bytes[at] = (uint8_t)((at * 31u + seed * 7u) >> (at % 3));
}

static void client_sends_a_record_of(size_t n) {
  fill(g_sent, n, (uint32_t)n);
  CHECK(mbedtls_ssl_write(&g_client, g_sent, n) == (int)n);
}

static void server_gets_the_record_of(size_t n) {
  size_t got = 0;
  for(uint32_t step = 0; step < STEPS_MAX && got < n; step++) {
    size_t most = n - got < SERVER_READ_BYTES ? n - got : SERVER_READ_BYTES;
    int32_t read = server_reads(g_got + got, most);
    CHECK(read > 0 || read == SC_TLS_AGAIN);
    if(read > 0) got += (size_t)read;
  }
  CHECK(got == n && memcmp(g_got, g_sent, n) == 0);
}

static void check_the_server_rests(void) {
  uint8_t byte;
  CHECK(server_reads(&byte, 1) == SC_TLS_AGAIN);
  server_rests();
  CHECK(g_server_bytes_held <= SERVER_HEAP_AT_REST_MAX_BYTES);
}

static void test_records_of_every_size_arrive_however_they_are_cut(
  const int* suites) {
  static const size_t sizes[] = {
    1,   400, 466,  467,  468,  475,  484,   485,
    512, 600, 1024, 2048, 4096, 9000, 16383, RECORD_MAX_BYTES};
  static const size_t cuts[] = {1, 2, 3, 4, 5, 6, 1460, PIPE_BYTES};
  connect_with(suites);
  for(size_t cut = 0; cut < sizeof cuts / sizeof cuts[0]; cut++) {
    g_to_server.most_per_read = cuts[cut];
    for(size_t at = 0; at < sizeof sizes / sizeof sizes[0]; at++) {
      client_sends_a_record_of(sizes[at]);
      server_gets_the_record_of(sizes[at]);
      check_the_server_rests();
    }
  }
  for(size_t at = 0; at < sizeof sizes / sizeof sizes[0]; at++)
    client_sends_a_record_of(sizes[at]);
  for(size_t at = 0; at < sizeof sizes / sizeof sizes[0]; at++) {
    fill(g_sent, sizes[at], (uint32_t)sizes[at]);
    server_gets_the_record_of(sizes[at]);
  }
  check_the_server_rests();
  hang_up();
}

static void test_a_record_arriving_in_two_halves_is_kept_in_between(void) {
  static const size_t arrived_first[] = {1, 3, 4, 5, 6, 100, 600, 8000};
  uint8_t byte;
  connect_with(CHACHA_ONLY);
  for(size_t at = 0; at < sizeof arrived_first / sizeof arrived_first[0];
      at++) {
    check_the_server_rests();
    client_sends_a_record_of(9000);
    size_t on_the_wire = g_to_server.written - g_to_server.read_at;
    g_to_server.still_on_the_way = on_the_wire - arrived_first[at];
    for(uint32_t look = 0; look < 3; look++) {
      CHECK(server_reads(&byte, 1) == SC_TLS_AGAIN);
      server_rests();
    }
    g_to_server.still_on_the_way = 0;
    server_gets_the_record_of(9000);
  }
  check_the_server_rests();
  hang_up();
}

static void test_a_long_record_waits_for_memory_then_arrives(void) {
  uint8_t byte;
  connect_with(CHACHA_ONLY);
  check_the_server_rests();
  for(size_t cut = 1; cut <= 6; cut++) {
    g_to_server.most_per_read = cut;
    client_sends_a_record_of(3000);
    g_is_server_out_of_memory = true;
    for(uint32_t look = 0; look < 20; look++)
      CHECK(server_reads(&byte, 1) == SC_TLS_AGAIN);
    g_is_server_out_of_memory = false;
    server_gets_the_record_of(3000);
    check_the_server_rests();
  }
  client_sends_a_record_of(200);
  g_is_server_out_of_memory = true;
  server_gets_the_record_of(200);
  g_is_server_out_of_memory = false;
  hang_up();
}

static void client_hears(size_t n) {
  size_t heard = 0;
  while(heard < n) {
    int got = mbedtls_ssl_read(&g_client, g_got + heard, n - heard);
    CHECK(got > 0);
    heard += (size_t)got;
  }
  CHECK(memcmp(g_got, g_sent, n) == 0);
}

static void test_a_reply_goes_out_whole_through_a_full_socket(
  const int* suites) {
  connect_with(suites);
  for(uint32_t round = 0; round < 40; round++) {
    size_t n = 1 + (round * 997u) % SERVER_WRITE_BYTES;
    check_the_server_rests();
    fill(g_sent, n, round);
    g_to_client.room = round * 113u;
    int32_t sent = server_writes(g_sent, n);
    if(sent == SC_TLS_AGAIN) {
      uint8_t byte;
      CHECK(server_reads(&byte, 1) == SC_TLS_AGAIN);
      server_rests();
      g_to_client.room = NEVER_FULL;
      sent = server_writes(g_sent, n);
    }
    CHECK(sent == (int32_t)n);
    g_to_client.room = NEVER_FULL;
    client_hears(n);
  }
  check_the_server_rests();
  hang_up();
}

static void test_a_reply_without_memory_is_tried_again(void) {
  connect_with(CHACHA_ONLY);
  check_the_server_rests();
  fill(g_sent, 100, 1);
  g_is_server_out_of_memory = true;
  CHECK(server_writes(g_sent, 100) == SC_TLS_AGAIN);
  g_is_server_out_of_memory = false;
  CHECK(server_writes(g_sent, 100) == 100);
  client_hears(100);
  hang_up();
}

static void test_a_record_no_peer_may_send_ends_the_session(void) {
  static const uint8_t header[] = {23, TLS_1_2_MAJOR, TLS_1_2_MINOR, 0xff,
                                   0xff};
  uint8_t byte;
  connect_with(CHACHA_ONLY);
  check_the_server_rests();
  size_t held = g_server_bytes_held;
  push(&g_to_server, header, sizeof header);
  CHECK(server_reads(&byte, 1) == -1);
  CHECK(g_server_bytes_held == held);
  hang_up();
}

static void test_the_close_is_said_from_buffers_at_rest(const int* suites) {
  uint8_t byte;
  connect_with(suites);
  check_the_server_rests();
  g_is_server_running = true;
  g_is_server_out_of_memory = true;
  sc_tls_session_end(&g_server, true);
  g_is_server_out_of_memory = false;
  g_is_server_running = false;
  CHECK(g_to_client.bytes[g_to_client.read_at] == ALERT_RECORD);
  CHECK(mbedtls_ssl_read(&g_client, &byte, 1) ==
        MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY);
  mbedtls_ssl_free(&g_client);
  mbedtls_ssl_config_free(&g_client_config);
  CHECK(g_server_bytes_held == 0);
}

int main(void) {
  mbedtls_entropy_init(&g_entropy);
  mbedtls_ctr_drbg_init(&g_random);
  CHECK(mbedtls_ctr_drbg_seed(&g_random, mbedtls_entropy_func, &g_entropy, NULL,
                              0) == 0);
  start_the_server();
  test_records_of_every_size_arrive_however_they_are_cut(CHACHA_ONLY);
  test_records_of_every_size_arrive_however_they_are_cut(AES_GCM_ONLY);
  test_a_record_arriving_in_two_halves_is_kept_in_between();
  test_a_long_record_waits_for_memory_then_arrives();
  test_a_reply_goes_out_whole_through_a_full_socket(CHACHA_ONLY);
  test_a_reply_goes_out_whole_through_a_full_socket(AES_GCM_ONLY);
  test_a_reply_without_memory_is_tried_again();
  test_a_record_no_peer_may_send_ends_the_session();
  test_the_close_is_said_from_buffers_at_rest(CHACHA_ONLY);
  test_the_close_is_said_from_buffers_at_rest(AES_GCM_ONLY);
  return TEST_DONE();
}
