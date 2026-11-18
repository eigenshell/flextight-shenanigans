/* SPDX-License-Identifier: GPL-2.0-or-later */
/* net.h: POSIX sockets, and mbedTLS for https. mbedTLS 3.6 (Debian
 * trixie, the pico-sdk) and 4.x (the dev box) differ in one place, the
 * RNG: 3.x seeds a ctr_drbg and hands it to the config, 4.x takes its
 * randomness from PSA. Both need psa_crypto_init for TLS 1.3. Every
 * mbedTLS call holds tls_lock (tls.h), shared with ftwebd's https; the
 * bios let go of it while they wait on the socket. */
#define _POSIX_C_SOURCE 200809L
#include "net.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef FTWEBD_TLS
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "tls.h"
#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#endif
#endif

#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif

/* close_notify on the way out: best effort, never a long wait */
#define CLOSE_NOTIFY_MS 1000

typedef struct net {
  /* held from a connect that succeeds to its close */
  pthread_mutex_t mu;
  int fd;
  bool is_tls;
  const char* ca_file;
  /* the bound of the TLS call in progress (the bio callbacks') */
  uint32_t io_timeout_ms;
#ifdef FTWEBD_TLS
  /* the roots read, the RNG seeded, conf set up: once */
  bool is_tls_ready;
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_x509_crt ca;
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
#endif
#endif
} net;

static net g_net = {.mu = PTHREAD_MUTEX_INITIALIZER, .fd = -1};

static uint32_t now_ms(void* context) {
  (void)context;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  /* safe: the ms wrap at 2^32 by design (differences stay right) */
  return (uint32_t)((uint64_t)now.tv_sec * 1000u +
                    (uint64_t)now.tv_nsec / 1000000u);
}

static void sleep_ms(void* context, uint32_t ms) {
  (void)context;
  struct timespec wait = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
  while(nanosleep(&wait, &wait) != 0 && errno == EINTR) continue;
}

/* 127/8, 10/8, 172.16/12, 192.168/16, 169.254/16, 100.64/10 (CGNAT:
 * Tailscale's) */
static bool is_lan4(uint32_t a) {
  return (a >> 24) == 127 ||
         (a >> 24) == 10 ||
         (a >> 20) == 0xac1 ||
         (a >> 16) == 0xc0a8 ||
         (a >> 16) == 0xa9fe ||
         (a >> 22) == (0x6440u >> 6);
}

bool net_is_lan_address(const struct sockaddr* address) {
  if(address->sa_family == AF_INET) {
    const struct sockaddr_in* a = (const struct sockaddr_in*)address;
    return is_lan4(ntohl(a->sin_addr.s_addr));
  }
  if(address->sa_family != AF_INET6) return false;
  const uint8_t* b = ((const struct sockaddr_in6*)address)->sin6_addr.s6_addr;
  static const uint8_t loopback[16] = {[15] = 1};
  static const uint8_t mapped[12] = {[10] = 0xff, [11] = 0xff};
  if(memcmp(b, loopback, 16) == 0) return true;
  if(memcmp(b, mapped, 12) == 0) {
    return is_lan4((uint32_t)b[12] << 24 |
                   (uint32_t)b[13] << 16 |
                   (uint32_t)b[14] << 8 |
                   b[15]);
  }
  /* fc00::/7 (unique local, Tailscale's fd7a:115c:a1e0::/48 in it),
   * fe80::/10 (link local) */
  return (b[0] & 0xfe) == 0xfc || (b[0] == 0xfe && (b[1] & 0xc0) == 0x80);
}

/* waits up to ms for events on fd; 1 ready, 0 timed out, -1 error */
static int wait_for(int fd, short events, uint32_t ms) {
  struct pollfd p = {fd, events, 0};
  uint32_t start = now_ms(NULL);
  for(;;) {
    uint32_t spent = now_ms(NULL) - start;
    if(spent >= ms) return 0;
    int n = poll(&p, 1, (int)(ms - spent));
    if(n > 0) return 1;
    if(n == 0) return 0;
    if(errno != EINTR) return -1;
  }
}

/* a non-blocking connect bounded by ms, then blocking again with
 * TCP_NODELAY; 0, or -1 with reason */
static int32_t connect_within(int fd, const struct addrinfo* a, uint32_t ms,
                              char reason[SC_REASON_MAX]) {
  int flags = fcntl(fd, F_GETFL);
  if(flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
    snprintf(reason, SC_REASON_MAX, "socket: %s", strerror(errno));
    return -1;
  }
  int error = 0;
  if(connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
    error = errno;
    if(error == EINPROGRESS) {
      socklen_t length = sizeof error;
      int ready = wait_for(fd, POLLOUT, ms);
      if(ready == 0) {
        snprintf(reason, SC_REASON_MAX, "connect: timed out");
        return -1;
      }
      if(ready < 0 ||
         getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0) {
        error = errno;
      }
    }
  }
  if(error != 0) {
    snprintf(reason, SC_REASON_MAX, "connect: %s", strerror(error));
    return -1;
  }
  int one = 1;
  if(fcntl(fd, F_SETFL, flags) != 0 ||
     setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one) != 0) {
    snprintf(reason, SC_REASON_MAX, "socket: %s", strerror(errno));
    return -1;
  }
  return 0;
}

/* n->fd connected to host:port (the first address that answers); 0, or
 * -1 with reason */
static int32_t open_socket(net* n, const char* host, uint16_t port, bool tls,
                           bool lan_only, uint32_t ms,
                           char reason[SC_REASON_MAX]) {
  struct addrinfo hints, *list;
  char service[8];
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  snprintf(service, sizeof service, "%u", (unsigned)port);
  int e = getaddrinfo(host, service, &hints, &list);
  if(e != 0) {
    snprintf(reason, SC_REASON_MAX, "%.120s: %s", host, gai_strerror(e));
    return -1;
  }
  snprintf(reason, SC_REASON_MAX, "%.120s: no address", host);
  /* every address refused as not LAN: -2 (no retry mends it) */
  bool is_refused = list != NULL;
  for(const struct addrinfo* a = list; a != NULL; a = a->ai_next) {
    if(tls == false && lan_only && net_is_lan_address(a->ai_addr) == false) {
      snprintf(reason, SC_REASON_MAX, "plain http for a LAN address only");
      continue;
    }
    is_refused = false;
    int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if(fd < 0) {
      snprintf(reason, SC_REASON_MAX, "socket: %s", strerror(errno));
      continue;
    }
    if(connect_within(fd, a, ms, reason) == 0) {
      n->fd = fd;
      break;
    }
    close(fd);
  }
  freeaddrinfo(list);
  if(n->fd >= 0) return 0;
  return is_refused ? -2 : -1;
}

/* all length bytes on the plain socket within ms; 0, or -1 */
static int32_t send_plain(int fd, const uint8_t* bytes, size_t length,
                          uint32_t ms) {
  uint32_t start = now_ms(NULL);
  while(length > 0) {
    uint32_t spent = now_ms(NULL) - start;
    if(spent >= ms || wait_for(fd, POLLOUT, ms - spent) != 1) return -1;
    ssize_t sent = send(fd, bytes, length, SEND_FLAGS);
    if(sent < 0 && errno == EINTR) continue;
    if(sent <= 0) return -1;
    bytes += sent;
    length -= (size_t)sent;
  }
  return 0;
}

/* > 0 bytes, 0 closed by the peer, -1 error or timeout */
static int32_t receive_plain(int fd, uint8_t* bytes, size_t capacity,
                             uint32_t ms) {
  for(;;) {
    if(wait_for(fd, POLLIN, ms) != 1) return -1;
    ssize_t got = recv(fd, bytes, capacity, 0);
    if(got < 0 && errno == EINTR) continue;
    return got < 0 ? -1 : (int32_t)got;
  }
}

#ifdef FTWEBD_TLS
/* "TLS: <what mbedTLS says>" */
static void tls_reason(int code, char reason[SC_REASON_MAX]) {
  char text[120];
  mbedtls_strerror(code, text, sizeof text);
  snprintf(reason, SC_REASON_MAX, "TLS: %s", text);
}

/* the bio: the fd under the TLS records, bounded by io_timeout_ms;
 * called with tls_lock held, let go while it waits on the socket */
static int bio_send(void* context, const unsigned char* bytes, size_t length) {
  net* n = context;
  int rc;
  tls_unlock();
  for(;;) {
    if(wait_for(n->fd, POLLOUT, n->io_timeout_ms) != 1) {
      rc = MBEDTLS_ERR_SSL_TIMEOUT;
      break;
    }
    ssize_t sent = send(n->fd, bytes, length, SEND_FLAGS);
    if(sent < 0 && errno == EINTR) continue;
    rc = sent < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : (int)sent;
    break;
  }
  tls_lock();
  return rc;
}

static int bio_receive(void* context, unsigned char* bytes, size_t capacity) {
  net* n = context;
  int rc;
  tls_unlock();
  for(;;) {
    if(wait_for(n->fd, POLLIN, n->io_timeout_ms) != 1) {
      rc = MBEDTLS_ERR_SSL_TIMEOUT;
      break;
    }
    ssize_t got = recv(n->fd, bytes, capacity, 0);
    if(got < 0 && errno == EINTR) continue;
    rc = got < 0 ? MBEDTLS_ERR_NET_RECV_FAILED : (int)got;
    break;
  }
  tls_lock();
  return rc;
}

/* An mbedTLS call returns this when it must only be called again (TLS
 * 1.3 also hands over session tickets mid-read). */
static bool is_again(int code) {
  return code == MBEDTLS_ERR_SSL_WANT_READ ||
         code == MBEDTLS_ERR_SSL_WANT_WRITE ||
         code == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET;
}

/* the roots, the RNG and the client config, once; 0, or -1 with reason
 * (tried again at the next connect); called with tls_lock held */
static int32_t tls_ready_locked(net* n, char reason[SC_REASON_MAX]) {
  if(n->is_tls_ready) return 0;
  psa_status_t status = psa_crypto_init();
  if(status != PSA_SUCCESS) {
    snprintf(reason, SC_REASON_MAX, "TLS: crypto init %d", (int)status);
    return -1;
  }
  mbedtls_x509_crt_init(&n->ca);
  mbedtls_ssl_config_init(&n->conf);
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_entropy_init(&n->entropy);
  mbedtls_ctr_drbg_init(&n->drbg);
#endif
  int code;
  /* > 0: some certificates of a system bundle did not parse; the rest
   * did */
  if(n->ca_file == NULL ||
     mbedtls_x509_crt_parse_file(&n->ca, n->ca_file) < 0) {
    snprintf(reason, SC_REASON_MAX, "TLS: cannot read the CA file %.150s",
             n->ca_file ? n->ca_file : "(none)");
#if MBEDTLS_VERSION_MAJOR < 4
  } else if((code = mbedtls_ctr_drbg_seed(&n->drbg, mbedtls_entropy_func,
                                          &n->entropy, NULL, 0)) != 0) {
    tls_reason(code, reason);
#endif
  } else if((code = mbedtls_ssl_config_defaults(
               &n->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
               MBEDTLS_SSL_PRESET_DEFAULT)) != 0) {
    tls_reason(code, reason);
  } else {
    mbedtls_ssl_conf_authmode(&n->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&n->conf, &n->ca, NULL);
#if MBEDTLS_VERSION_MAJOR < 4
    mbedtls_ssl_conf_rng(&n->conf, mbedtls_ctr_drbg_random, &n->drbg);
#endif
    n->is_tls_ready = true;
    return 0;
  }
  mbedtls_ssl_config_free(&n->conf);
  mbedtls_x509_crt_free(&n->ca);
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ctr_drbg_free(&n->drbg);
  mbedtls_entropy_free(&n->entropy);
#endif
  return -1;
}

static int32_t tls_ready(net* n, char reason[SC_REASON_MAX]) {
  tls_lock();
  int32_t rc = tls_ready_locked(n, reason);
  tls_unlock();
  return rc;
}

/* the handshake on n->fd: the chain verified against the roots and the
 * certificate's name against host; 0, or -1 with reason */
static int32_t tls_start(net* n, const char* host, uint32_t ms,
                         char reason[SC_REASON_MAX]) {
  tls_lock();
  mbedtls_ssl_init(&n->ssl);
  n->is_tls = true;
  n->io_timeout_ms = ms;
  int code = mbedtls_ssl_setup(&n->ssl, &n->conf);
  if(code == 0) code = mbedtls_ssl_set_hostname(&n->ssl, host);
  if(code == 0) {
    mbedtls_ssl_set_bio(&n->ssl, n, bio_send, bio_receive, NULL);
    do {
      code = mbedtls_ssl_handshake(&n->ssl);
    } while(is_again(code));
  }
  tls_unlock();
  if(code == 0) return 0;
  tls_reason(code, reason);
  /* a certificate that does not verify (chain or name) stays so */
  return code == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ? -2 : -1;
}
#endif

static void drop(net* n) {
#ifdef FTWEBD_TLS
  if(n->is_tls) {
    n->io_timeout_ms = CLOSE_NOTIFY_MS;
    tls_lock();
    (void)mbedtls_ssl_close_notify(&n->ssl);
    mbedtls_ssl_free(&n->ssl);
    tls_unlock();
  }
#endif
  n->is_tls = false;
  if(n->fd >= 0) close(n->fd);
  n->fd = -1;
}

/* the connect itself, the lock held; on a failure dropped */
static int32_t open_connection(net* n, const char* host, uint16_t port,
                               bool tls, bool lan_only, uint32_t timeout_ms,
                               char reason[SC_REASON_MAX]) {
  int32_t rc = -1;
#ifdef FTWEBD_TLS
  /* the roots first: no byte goes out unless it can be verified (no
   * roots: -2, the next frame would find none either) */
  if(tls && tls_ready(n, reason) != 0) {
    rc = -2;
  } else {
    rc = open_socket(n, host, port, tls, lan_only, timeout_ms, reason);
  }
  if(rc == 0 && tls) rc = tls_start(n, host, timeout_ms, reason);
#else
  if(tls) {
    snprintf(reason, SC_REASON_MAX, "TLS not built in");
    rc = -2;
  } else {
    rc = open_socket(n, host, port, tls, lan_only, timeout_ms, reason);
  }
#endif
  if(rc != 0) drop(n);
  return rc;
}

static int32_t net_connect(void* context, const char* host, uint16_t port,
                           bool tls, bool lan_only, uint32_t timeout_ms,
                           char reason[SC_REASON_MAX]) {
  net* n = context;
  pthread_mutex_lock(&n->mu);
  int32_t rc =
    open_connection(n, host, port, tls, lan_only, timeout_ms, reason);
  if(rc != 0) pthread_mutex_unlock(&n->mu);
  return rc;
}

/* net_held_ops': the hold is the caller's (net_try_hold) */
static int32_t held_connect(void* context, const char* host, uint16_t port,
                            bool tls, bool lan_only, uint32_t timeout_ms,
                            char reason[SC_REASON_MAX]) {
  return open_connection(context, host, port, tls, lan_only, timeout_ms,
                         reason);
}

static int32_t net_send(void* context, const uint8_t* bytes, size_t length,
                        uint32_t timeout_ms) {
  net* n = context;
  if(n->fd < 0) return -1;
#ifdef FTWEBD_TLS
  if(n->is_tls) {
    n->io_timeout_ms = timeout_ms;
    while(length > 0) {
      tls_lock();
      int sent = mbedtls_ssl_write(&n->ssl, bytes, length);
      tls_unlock();
      if(is_again(sent)) continue;
      if(sent <= 0) return -1;
      bytes += sent;
      length -= (size_t)sent;
    }
    return 0;
  }
#endif
  return send_plain(n->fd, bytes, length, timeout_ms);
}

static int32_t net_receive(void* context, uint8_t* bytes, size_t capacity,
                           uint32_t timeout_ms) {
  net* n = context;
  if(n->fd < 0) return -1;
#ifdef FTWEBD_TLS
  if(n->is_tls) {
    int got;
    n->io_timeout_ms = timeout_ms;
    tls_lock();
    do {
      got = mbedtls_ssl_read(&n->ssl, bytes, capacity);
    } while(is_again(got));
    tls_unlock();
    /* the peer's close, with or without close_notify (HTTP frames its
     * own bodies) */
    if(got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ||
       got == MBEDTLS_ERR_SSL_CONN_EOF ||
       got == 0) {
      return 0;
    }
    return got < 0 ? -1 : got;
  }
#endif
  return receive_plain(n->fd, bytes, capacity, timeout_ms);
}

static void net_close(void* context) {
  net* n = context;
  if(n->fd < 0) return;
  drop(n);
  pthread_mutex_unlock(&n->mu);
}

static void held_close(void* context) {
  net* n = context;
  if(n->fd >= 0) drop(n);
}

int32_t net_try_hold(void) {
  return pthread_mutex_trylock(&g_net.mu) == 0 ? 0 : -1;
}

sc_net_ops net_held_ops(const char* ca_file) {
  g_net.ca_file = ca_file;
  sc_net_ops ops = {&g_net,     held_connect, net_send, net_receive,
                    held_close, now_ms,       sleep_ms};
  return ops;
}

void net_release(void) {
  if(g_net.fd >= 0) drop(&g_net);
  pthread_mutex_unlock(&g_net.mu);
}

sc_net_ops net_posix_ops(const char* ca_file) {
  pthread_mutex_lock(&g_net.mu);
  g_net.ca_file = ca_file;
  pthread_mutex_unlock(&g_net.mu);
  sc_net_ops ops = {&g_net,    net_connect, net_send, net_receive,
                    net_close, now_ms,      sleep_ms};
  return ops;
}
