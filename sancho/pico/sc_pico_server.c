/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_server.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lwip/err.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "mbedtls/error.h"
#include "mbedtls/ssl.h"
#include "sc_conn.h"
#include "sc_pico_log.h"
#include "sc_pico_tls.h"

#define LWIP_U16_COUNT_MAX 0xffffu

typedef enum { SLOT_FREE, SLOT_HANDSHAKE, SLOT_HTTP } slot_phase;

typedef struct slot {
  slot_phase phase;
  struct tcp_pcb* pcb;
  struct pbuf* received_unread;
  bool is_peer_closed;
  bool is_broken;
  uint32_t taken_ms;
  uint32_t polled_ms;
  uint32_t last_ack_ms;
  uint32_t unacked_timeout_ms_or_zero;
  mbedtls_ssl_context ssl;
  sc_conn http;
} slot;

typedef struct waiter {
  struct tcp_pcb* pcb;
  struct pbuf* received_unread;
  bool is_peer_closed;
} waiter;

_Static_assert(SC_PICO_FULL_SEND_WINDOWS_AT_ONCE* TCP_SND_BUF +
                   SC_PICO_HEAP_LEFT_FOR_ACKS_AND_CONTROL <=
                 MEM_SIZE,
               "lwIP's heap holds the full send windows and the control "
               "packets; one more bulk sender waits on ERR_MEM in bio_send");
_Static_assert(SC_PICO_FULL_SEND_WINDOWS_AT_ONCE <= SC_PICO_SERVER_CONNECTIONS,
               "no more full windows than connections");

static slot slots[SC_PICO_SERVER_CONNECTIONS];
static waiter waiting_oldest_first[SC_PICO_SERVER_WAITING];
static uint32_t waiting_count;
static struct tcp_pcb* listener;
static const sc_conn_config* conn_config;
static bool is_heap_shortage_logged;

static waiter* find_waiting(const struct tcp_pcb* pcb) {
  for(uint32_t index = 0; index < waiting_count; index++) {
    if(waiting_oldest_first[index].pcb == pcb) {
      return &waiting_oldest_first[index];
    }
  }
  return NULL;
}

static void forget_waiting(waiter* w) {
  size_t index = (size_t)(w - waiting_oldest_first);
  memmove(&waiting_oldest_first[index], &waiting_oldest_first[index + 1],
          (waiting_count - index - 1) * sizeof waiting_oldest_first[0]);
  waiting_count--;
}

static err_t on_waiting_receive(void* arg, struct tcp_pcb* pcb, struct pbuf* p,
                                err_t err) {
  (void)arg;
  (void)err;
  waiter* w = find_waiting(pcb);
  if(w == NULL) {
    if(p != NULL) pbuf_free(p);
    return ERR_OK;
  }
  if(p != NULL) {
    if(w->received_unread == NULL) {
      w->received_unread = p;
    } else {
      pbuf_cat(w->received_unread, p);
    }
    return ERR_OK;
  }
  if(w->received_unread != NULL) {
    w->is_peer_closed = true;
    return ERR_OK;
  }
  forget_waiting(w);
  tcp_arg(pcb, NULL);
  tcp_recv(pcb, NULL);
  tcp_err(pcb, NULL);
  if(tcp_close(pcb) != ERR_OK) {
    tcp_abort(pcb);
    return ERR_ABRT;
  }
  return ERR_OK;
}

static void on_waiting_error(void* arg, err_t err) {
  (void)err;
  waiter* w = find_waiting(arg);
  if(w == NULL) return;
  if(w->received_unread != NULL) pbuf_free(w->received_unread);
  forget_waiting(w);
}

static err_t on_accept(void* arg, struct tcp_pcb* pcb, err_t err) {
  (void)arg;
  if(err != ERR_OK || pcb == NULL) return ERR_VAL;
  if(waiting_count == SC_PICO_SERVER_WAITING) {
    tcp_abort(pcb);
    return ERR_ABRT;
  }
  tcp_nagle_disable(pcb);
  tcp_arg(pcb, pcb);
  tcp_recv(pcb, on_waiting_receive);
  tcp_err(pcb, on_waiting_error);
  waiter* w = &waiting_oldest_first[waiting_count++];
  w->pcb = pcb;
  w->received_unread = NULL;
  w->is_peer_closed = false;
  return ERR_OK;
}

static err_t on_receive(void* arg, struct tcp_pcb* pcb, struct pbuf* p,
                        err_t err) {
  slot* s = arg;
  (void)pcb;
  (void)err;
  if(p == NULL) {
    s->is_peer_closed = true;
    return ERR_OK;
  }
  if(s->received_unread == NULL) {
    s->received_unread = p;
  } else {
    pbuf_cat(s->received_unread, p);
  }
  return ERR_OK;
}

static err_t on_sent(void* arg, struct tcp_pcb* pcb, u16_t length) {
  slot* s = arg;
  (void)pcb;
  (void)length;
  s->last_ack_ms = s->polled_ms;
  return ERR_OK;
}

static void on_error(void* arg, err_t err) {
  slot* s = arg;
  (void)err;
  s->pcb = NULL;
  s->is_broken = true;
}

static int bio_send(void* context, const unsigned char* bytes, size_t length) {
  slot* s = context;
  if(s->pcb == NULL) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  size_t room_within_sndbuf = tcp_sndbuf(s->pcb);
  if(room_within_sndbuf > length) room_within_sndbuf = length;
  if(room_within_sndbuf == 0) return MBEDTLS_ERR_SSL_WANT_WRITE;
  bool was_idle = s->pcb->snd_queuelen == 0;
  err_t err =
    tcp_write(s->pcb, bytes, (u16_t)room_within_sndbuf, TCP_WRITE_FLAG_COPY);
  if(err == ERR_MEM) return MBEDTLS_ERR_SSL_WANT_WRITE;
  if(err != ERR_OK) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  if(was_idle) s->last_ack_ms = s->polled_ms;
  return (int)room_within_sndbuf;
}

static int bio_receive(void* context, unsigned char* bytes, size_t length) {
  slot* s = context;
  if(s->received_unread == NULL) {
    if(s->is_peer_closed) return 0;
    if(s->is_broken || s->pcb == NULL) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return MBEDTLS_ERR_SSL_WANT_READ;
  }
  if(length > LWIP_U16_COUNT_MAX) length = LWIP_U16_COUNT_MAX;
  u16_t taken = pbuf_copy_partial(s->received_unread, bytes, (u16_t)length, 0);
  s->received_unread = pbuf_free_header(s->received_unread, taken);
  if(s->pcb != NULL) tcp_recved(s->pcb, taken);
  return taken;
}

static int32_t conn_read(void* context, char* b, size_t n) {
  slot* s = context;
  int got = mbedtls_ssl_read(&s->ssl, (unsigned char*)b, n);
  if(got > 0) return got;
  switch(got) {
    case MBEDTLS_ERR_SSL_WANT_READ:
    case MBEDTLS_ERR_SSL_WANT_WRITE:
      return SC_CONN_AGAIN;
    case 0:
    case MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY:
    case MBEDTLS_ERR_SSL_CONN_EOF:
      return 0;
    default:
      return -1;
  }
}

static int32_t conn_write(void* context, const char* b, size_t n) {
  slot* s = context;
  int sent = mbedtls_ssl_write(&s->ssl, (const unsigned char*)b, n);
  if(sent >= 0) return sent;
  if(sent == MBEDTLS_ERR_SSL_WANT_READ || sent == MBEDTLS_ERR_SSL_WANT_WRITE)
    return SC_CONN_AGAIN;
  return -1;
}

static void set_timeout(void* context, uint32_t ms) {
  slot* s = context;
  s->unacked_timeout_ms_or_zero = ms;
}

static void free_slot(slot* s, bool is_graceful) {
  if(s->phase == SLOT_HTTP) sc_conn_close(&s->http);
  if(s->pcb != NULL) {
    if(is_graceful && s->phase == SLOT_HTTP) {
      mbedtls_ssl_close_notify(&s->ssl);
    }
    tcp_arg(s->pcb, NULL);
    tcp_recv(s->pcb, NULL);
    tcp_sent(s->pcb, NULL);
    tcp_err(s->pcb, NULL);
    if(is_graceful == false || tcp_close(s->pcb) != ERR_OK) tcp_abort(s->pcb);
  }
  if(s->received_unread != NULL) pbuf_free(s->received_unread);
  mbedtls_ssl_free(&s->ssl);
  memset(s, 0, sizeof *s);
  s->phase = SLOT_FREE;
}

static bool take_oldest_waiting(slot* s, uint32_t now) {
  waiter w = waiting_oldest_first[0];
  memset(s, 0, sizeof *s);
  mbedtls_ssl_init(&s->ssl);
  if(mbedtls_ssl_setup(&s->ssl, sc_pico_tls_config_or_null()) != 0) {
    if(is_heap_shortage_logged == false) {
      sc_pico_log("https: no memory for a TLS session: a connection waits");
      is_heap_shortage_logged = true;
    }
    mbedtls_ssl_free(&s->ssl);
    memset(s, 0, sizeof *s);
    s->phase = SLOT_FREE;
    return false;
  }
  is_heap_shortage_logged = false;
  forget_waiting(&waiting_oldest_first[0]);
  struct tcp_pcb* pcb = w.pcb;
  s->received_unread = w.received_unread;
  s->is_peer_closed = w.is_peer_closed;
  s->pcb = pcb;
  s->phase = SLOT_HANDSHAKE;
  s->taken_ms = now;
  s->polled_ms = now;
  s->last_ack_ms = now;
  mbedtls_ssl_set_bio(&s->ssl, s, bio_send, bio_receive, NULL);
  tcp_arg(pcb, s);
  tcp_recv(pcb, on_receive);
  tcp_sent(pcb, on_sent);
  tcp_err(pcb, on_error);
  return true;
}

static void begin_http(slot* s, uint32_t now) {
  sc_conn_io io = {conn_read, conn_write, set_timeout, s};
  s->phase = SLOT_HTTP;
  sc_conn_begin(&s->http, conn_config, &io, false, now);
  sc_conn_input(&s->http, now);
}

static void step_handshake(slot* s, uint32_t now) {
  int code = mbedtls_ssl_handshake(&s->ssl);
  if(code == 0) {
    begin_http(s, now);
    return;
  }
  bool is_waiting =
    code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE;
  if(is_waiting && now - s->taken_ms < SC_PICO_SERVER_HANDSHAKE_TIMEOUT_MS) {
    return;
  }
  free_slot(s, false);
}

static void step_http(slot* s, uint32_t now) {
  bool has_input = s->received_unread != NULL ||
                   s->is_peer_closed ||
                   mbedtls_ssl_get_bytes_avail(&s->ssl) > 0;
  if(has_input) sc_conn_input(&s->http, now);
  sc_conn_output(&s->http, now);
  bool is_unacked = s->pcb != NULL && s->pcb->snd_queuelen != 0;
  bool was_open = s->http.state != SC_CONN_CLOSED;
  sc_conn_close_if_stalled(&s->http, now);
  bool is_peer_dead = was_open && s->http.state == SC_CONN_CLOSED && is_unacked;
  bool is_unacked_past_timeout =
    s->unacked_timeout_ms_or_zero != 0 &&
    is_unacked &&
    now - s->last_ack_ms >= s->unacked_timeout_ms_or_zero;
  if(is_unacked_past_timeout) {
    sc_conn_close(&s->http);
    is_peer_dead = true;
  }
  if(s->http.state == SC_CONN_CLOSED) free_slot(s, is_peer_dead == false);
}

static bool is_idle_between_requests(slot* s) {
  return s->phase == SLOT_HTTP &&
         sc_conn_is_idle(&s->http) &&
         s->received_unread == NULL &&
         s->is_peer_closed == false &&
         mbedtls_ssl_get_bytes_avail(&s->ssl) == 0;
}

static slot* find_free_or_idle_slot(void) {
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    if(slots[index].phase == SLOT_FREE) return &slots[index];
  }
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    slot* s = &slots[index];
    if(is_idle_between_requests(s)) {
      free_slot(s, true);
      return s;
    }
  }
  return NULL;
}

int32_t sc_pico_server_start(const sc_conn_config* config) {
  if(sc_pico_tls_config_or_null() == NULL) return -1;
  conn_config = config;
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    memset(&slots[index], 0, sizeof slots[index]);
    slots[index].phase = SLOT_FREE;
  }
  struct tcp_pcb* pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
  if(pcb == NULL) return -1;
  if(tcp_bind(pcb, IP_ANY_TYPE, SC_PICO_SERVER_PORT) != ERR_OK) {
    tcp_close(pcb);
    return -1;
  }
  listener = tcp_listen_with_backlog(pcb, SC_PICO_SERVER_WAITING);
  if(listener == NULL) {
    tcp_close(pcb);
    return -1;
  }
  tcp_accept(listener, on_accept);
  return 0;
}

bool sc_pico_server_poll_is_busy(uint32_t now_ms) {
  bool is_busy = false;
  while(waiting_count > 0) {
    slot* s = find_free_or_idle_slot();
    if(s == NULL) break;
    if(take_oldest_waiting(s, now_ms) == false) break;
  }
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    slot* s = &slots[index];
    if(s->phase == SLOT_FREE) continue;
    if(s->is_broken) {
      free_slot(s, false);
      continue;
    }
    s->polled_ms = now_ms;
    if(s->phase == SLOT_HANDSHAKE) {
      step_handshake(s, now_ms);
    } else {
      step_http(s, now_ms);
    }
    if(s->phase == SLOT_FREE) continue;
    if(s->pcb != NULL) tcp_output(s->pcb);
    is_busy = is_busy ||
              s->phase == SLOT_HANDSHAKE ||
              sc_conn_is_stream(&s->http) ||
              sc_conn_has_output(&s->http);
  }
  return is_busy || waiting_count > 0;
}

void sc_pico_server_drop_handshakes(void) {
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    if(slots[index].phase == SLOT_HANDSHAKE) free_slot(&slots[index], false);
  }
}

uint32_t sc_pico_server_connections_in_use(void) {
  uint32_t count = 0;
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    if(slots[index].phase != SLOT_FREE) count++;
  }
  return count;
}

uint32_t sc_pico_server_connections_waiting(void) { return waiting_count; }
