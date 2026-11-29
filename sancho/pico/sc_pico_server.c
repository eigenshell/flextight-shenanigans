/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_server.h. A connection's received pbufs queue in its slot and
 * are taken by mbedTLS's reads (tcp_recved as they go: the window is
 * the flow control); its writes go into lwIP's send buffer as far as
 * it has room (copied), the rest waits for the next turn. A waiting
 * connection's bytes queue the same way, unacknowledged (refusing them
 * would make lwIP drop every later segment: a ClientHello of two
 * segments would wait for the browser's retransmit), and move to its
 * slot with it. A connection whose peer is dead (its data unacked past
 * its limit, a reply unread) is aborted, not closed: lwIP would keep its
 * unsent bytes in the shared heap for minutes of retransmits. lwIP's
 * callbacks run inside cyw43_arch_poll on core 0; nothing here runs
 * anywhere else. */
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

/* lwIP's tcp_recved and pbuf_copy_partial count in 16 bits */
#define READ_MAX 0xffffu

typedef enum { SLOT_FREE, SLOT_HANDSHAKE, SLOT_HTTP } slot_phase;

typedef struct slot {
  slot_phase phase;
  struct tcp_pcb* pcb;
  /* received, not yet read by mbedTLS */
  struct pbuf* in;
  /* the peer's FIN came; lwIP freed the PCB (its error callback) */
  bool is_peer_closed;
  bool is_broken;
  /* the slot took the connection; the last ACK of our data */
  uint32_t since_ms;
  uint32_t acked_ms;
  /* unacknowledged data this long breaks it (sc_conn_io's set_timeout;
   * 0: none) */
  uint32_t timeout_ms;
  mbedtls_ssl_context ssl;
  sc_conn http;
} slot;

/* A connection accepted, waiting for a slot. */
typedef struct waiter {
  struct tcp_pcb* pcb;
  /* its bytes so far (not acknowledged: the window holds the rest) */
  struct pbuf* in;
  bool is_peer_closed;
} waiter;

static slot slots[SC_PICO_SERVER_CONNECTIONS];
/* the oldest first */
static waiter waiting[SC_PICO_SERVER_WAITING];
static uint32_t waiting_count;
static struct tcp_pcb* listener;
static const sc_conn_config* conn_config;
/* the loop's clock for the callbacks (set by each poll) */
static uint32_t clock_ms;
/* the last heap shortage logged (only the first of a run is said) */
static bool is_short_logged;

/* --- the waiting connections */

/* the waiting entry of pcb (NULL: none) */
static waiter* find_waiting(const struct tcp_pcb* pcb) {
  for(uint32_t index = 0; index < waiting_count; index++) {
    if(waiting[index].pcb == pcb) return &waiting[index];
  }
  return NULL;
}

/* w off the list (its bytes stay where they are: the caller's) */
static void forget_waiting(waiter* w) {
  size_t index = (size_t)(w - waiting);
  memmove(&waiting[index], &waiting[index + 1],
          (waiting_count - index - 1) * sizeof waiting[0]);
  waiting_count--;
}

/* a waiting connection's bytes: queued for its slot; a FIN with nothing
 * before it: it goes */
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
    if(w->in == NULL) {
      w->in = p;
    } else {
      pbuf_cat(w->in, p);
    }
    return ERR_OK;
  }
  if(w->in != NULL) {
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

/* lwIP freed a waiting connection's PCB (a reset) */
static void on_waiting_error(void* arg, err_t err) {
  (void)err;
  waiter* w = find_waiting(arg);
  if(w == NULL) return;
  if(w->in != NULL) pbuf_free(w->in);
  forget_waiting(w);
}

static err_t on_accept(void* arg, struct tcp_pcb* pcb, err_t err) {
  (void)arg;
  if(err != ERR_OK || pcb == NULL) return ERR_VAL;
  if(waiting_count == SC_PICO_SERVER_WAITING) {
    tcp_abort(pcb);
    return ERR_ABRT;
  }
  /* a reply goes out at once: no Nagle wait for the client's delayed
   * ACK */
  tcp_nagle_disable(pcb);
  tcp_arg(pcb, pcb);
  tcp_recv(pcb, on_waiting_receive);
  tcp_err(pcb, on_waiting_error);
  waiter* w = &waiting[waiting_count++];
  w->pcb = pcb;
  w->in = NULL;
  w->is_peer_closed = false;
  return ERR_OK;
}

/* --- a slot's TCP */

static err_t on_receive(void* arg, struct tcp_pcb* pcb, struct pbuf* p,
                        err_t err) {
  slot* s = arg;
  (void)pcb;
  (void)err;
  if(p == NULL) {
    s->is_peer_closed = true;
    return ERR_OK;
  }
  if(s->in == NULL) {
    s->in = p;
  } else {
    pbuf_cat(s->in, p);
  }
  return ERR_OK;
}

static err_t on_sent(void* arg, struct tcp_pcb* pcb, u16_t length) {
  slot* s = arg;
  (void)pcb;
  (void)length;
  s->acked_ms = clock_ms;
  return ERR_OK;
}

static void on_error(void* arg, err_t err) {
  slot* s = arg;
  (void)err;
  /* lwIP freed the PCB already */
  s->pcb = NULL;
  s->is_broken = true;
}

/* mbedTLS's send: into lwIP's send buffer, as much as it has room for */
static int bio_send(void* context, const unsigned char* bytes, size_t length) {
  slot* s = context;
  if(s->pcb == NULL) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  size_t room = tcp_sndbuf(s->pcb);
  if(room > length) room = length;
  if(room == 0) return MBEDTLS_ERR_SSL_WANT_WRITE;
  bool was_idle = s->pcb->snd_queuelen == 0;
  /* safe: room <= tcp_sndbuf, a 16-bit count */
  err_t err = tcp_write(s->pcb, bytes, (u16_t)room, TCP_WRITE_FLAG_COPY);
  if(err == ERR_MEM) return MBEDTLS_ERR_SSL_WANT_WRITE;
  if(err != ERR_OK) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  if(was_idle) s->acked_ms = clock_ms;
  /* safe: room <= length, and under 64 KiB */
  return (int)room;
}

/* mbedTLS's receive: from the queued pbufs; the window opens by what was
 * taken */
static int bio_receive(void* context, unsigned char* bytes, size_t length) {
  slot* s = context;
  if(s->in == NULL) {
    if(s->is_peer_closed) return 0;
    if(s->is_broken || s->pcb == NULL) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return MBEDTLS_ERR_SSL_WANT_READ;
  }
  if(length > READ_MAX) length = READ_MAX;
  /* safe: length <= READ_MAX */
  u16_t taken = pbuf_copy_partial(s->in, bytes, (u16_t)length, 0);
  s->in = pbuf_free_header(s->in, taken);
  if(s->pcb != NULL) tcp_recved(s->pcb, taken);
  return taken;
}

/* --- a slot's HTTP (sc_conn_io): plain bytes through TLS */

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
  s->timeout_ms = ms;
}

/* --- a slot */

static void free_slot(slot* s, bool is_graceful) {
  if(s->phase == SLOT_HTTP) sc_conn_close(&s->http);
  if(s->pcb != NULL) {
    if(is_graceful && s->phase == SLOT_HTTP) {
      /* best effort: the alert into the send buffer, if it fits */
      mbedtls_ssl_close_notify(&s->ssl);
    }
    tcp_arg(s->pcb, NULL);
    tcp_recv(s->pcb, NULL);
    tcp_sent(s->pcb, NULL);
    tcp_err(s->pcb, NULL);
    if(is_graceful == false || tcp_close(s->pcb) != ERR_OK) tcp_abort(s->pcb);
  }
  if(s->in != NULL) pbuf_free(s->in);
  mbedtls_ssl_free(&s->ssl);
  memset(s, 0, sizeof *s);
  s->phase = SLOT_FREE;
}

/* the oldest waiting connection into s: false when its TLS session has
 * no memory now (it keeps waiting; said once) */
static bool take_waiting(slot* s, uint32_t now) {
  waiter w = waiting[0];
  memset(s, 0, sizeof *s);
  mbedtls_ssl_init(&s->ssl);
  if(mbedtls_ssl_setup(&s->ssl, sc_pico_tls_config()) != 0) {
    if(is_short_logged == false) {
      sc_pico_log("https: no memory for a TLS session: a connection waits");
      is_short_logged = true;
    }
    mbedtls_ssl_free(&s->ssl);
    memset(s, 0, sizeof *s);
    s->phase = SLOT_FREE;
    return false;
  }
  is_short_logged = false;
  forget_waiting(&waiting[0]);
  struct tcp_pcb* pcb = w.pcb;
  s->in = w.in;
  s->is_peer_closed = w.is_peer_closed;
  s->pcb = pcb;
  s->phase = SLOT_HANDSHAKE;
  s->since_ms = now;
  s->acked_ms = now;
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
  /* the request may have come with the handshake's last flight */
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
  if(is_waiting && now - s->since_ms < SC_PICO_SERVER_HANDSHAKE_MS) return;
  free_slot(s, false);
}

static void step_http(slot* s, uint32_t now) {
  bool has_input = s->in != NULL ||
                   s->is_peer_closed ||
                   mbedtls_ssl_get_bytes_avail(&s->ssl) > 0;
  if(has_input) sc_conn_input(&s->http, now);
  sc_conn_output(&s->http, now);
  bool is_unacked = s->pcb != NULL && s->pcb->snd_queuelen != 0;
  bool was_open = s->http.state != SC_CONN_CLOSED;
  sc_conn_look_at_time(&s->http, now);
  /* closed by its timers with our bytes still unacknowledged (a reply
   * nobody reads): the peer is gone */
  bool is_dead = was_open && s->http.state == SC_CONN_CLOSED && is_unacked;
  /* a dead page: its data unacknowledged past the stream's limit */
  if(s->timeout_ms != 0 && is_unacked && now - s->acked_ms >= s->timeout_ms) {
    sc_conn_close(&s->http);
    is_dead = true;
  }
  if(s->http.state == SC_CONN_CLOSED) free_slot(s, is_dead == false);
}

/* kept alive between requests with nothing of the next one anywhere:
 * not in its HTTP, not in its pbufs, not inside mbedTLS */
static bool is_idle(slot* s) {
  return s->phase == SLOT_HTTP &&
         sc_conn_is_idle(&s->http) &&
         s->in == NULL &&
         s->is_peer_closed == false &&
         mbedtls_ssl_get_bytes_avail(&s->ssl) == 0;
}

/* a free slot, or one an idle kept-alive connection gives up for a
 * waiting one; NULL: none */
static slot* find_room(void) {
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    if(slots[index].phase == SLOT_FREE) return &slots[index];
  }
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    slot* s = &slots[index];
    if(is_idle(s)) {
      free_slot(s, true);
      return s;
    }
  }
  return NULL;
}

/* --- the public functions */

int32_t sc_pico_server_start(const sc_conn_config* config) {
  if(sc_pico_tls_config() == NULL) return -1;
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

bool sc_pico_server_poll(uint32_t now_ms) {
  bool is_busy = false;
  clock_ms = now_ms;
  while(waiting_count > 0) {
    slot* s = find_room();
    if(s == NULL) break;
    /* no memory for its session: the rest wait too, for the next turn */
    if(take_waiting(s, now_ms) == false) break;
  }
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    slot* s = &slots[index];
    if(s->phase == SLOT_FREE) continue;
    if(s->is_broken) {
      free_slot(s, false);
      continue;
    }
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

uint32_t sc_pico_server_in_use(void) {
  uint32_t count = 0;
  for(size_t index = 0; index < SC_PICO_SERVER_CONNECTIONS; index++) {
    if(slots[index].phase != SLOT_FREE) count++;
  }
  return count;
}

uint32_t sc_pico_server_waiting(void) { return waiting_count; }
