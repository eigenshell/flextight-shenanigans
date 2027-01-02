/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_connection.h"

#include <errno.h>
#include <fcntl.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/x509_crt.h>
#include <netdb.h>
#include <poll.h>
#include <psa/crypto.h>
#include <pthread.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "ft_sha256.h"

#define NO_SOCKET (-1)
#ifndef STOP_LOOK_EVERY_MS
#define STOP_LOOK_EVERY_MS 100
#endif
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000
#define RANDOM_PERSONALISATION "qx"

typedef enum socket_wait {
  SOCKET_READY,
  SOCKET_TIMED_OUT,
  SOCKET_STOPPED,
  SOCKET_FAILED
} socket_wait;

static struct {
  bool is_ready;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context random_bits;
  mbedtls_ssl_config settings;
} g_tls;

static pthread_mutex_t g_tls_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * MS_PER_SECOND +
         (uint64_t)now.tv_nsec / NS_PER_MS;
}

bool qx_cli_is_stop_asked(qx_cli_stop_flag* stop_or_null) {
  return stop_or_null != NULL &&
         __atomic_load_n(stop_or_null, __ATOMIC_SEQ_CST) != 0;
}

void qx_cli_ask_to_stop(volatile sig_atomic_t* stop) {
  __atomic_store_n(stop, 1, __ATOMIC_SEQ_CST);
}

static socket_wait wait_for_socket(int32_t socket_descriptor, int16_t events,
                                   uint32_t timeout_ms,
                                   qx_cli_stop_flag* stop_or_null) {
  uint64_t deadline_ms = now_ms() + timeout_ms;
  for(;;) {
    if(qx_cli_is_stop_asked(stop_or_null)) return SOCKET_STOPPED;
    uint64_t now = now_ms();
    if(now >= deadline_ms) return SOCKET_TIMED_OUT;
    uint64_t left_ms = deadline_ms - now;
    struct pollfd watched = {socket_descriptor, events, 0};
    int ready =
      poll(&watched, 1,
           left_ms < STOP_LOOK_EVERY_MS ? (int)left_ms : STOP_LOOK_EVERY_MS);
    if(ready > 0) return SOCKET_READY;
    if(ready < 0 && errno != EINTR) return SOCKET_FAILED;
  }
}

static int32_t start_tls_settings(ft_err* error) {
  if(g_tls.is_ready) return 0;
  if(psa_crypto_init() != PSA_SUCCESS) {
    return ft_fail(error, "TLS: the crypto library did not start");
  }
  mbedtls_entropy_init(&g_tls.entropy);
  mbedtls_ctr_drbg_init(&g_tls.random_bits);
  mbedtls_ssl_config_init(&g_tls.settings);
  static const char personal[] = RANDOM_PERSONALISATION;
  if(mbedtls_ctr_drbg_seed(&g_tls.random_bits, mbedtls_entropy_func,
                           &g_tls.entropy, (const unsigned char*)personal,
                           sizeof personal - 1) != 0 ||
     mbedtls_ssl_config_defaults(&g_tls.settings, MBEDTLS_SSL_IS_CLIENT,
                                 MBEDTLS_SSL_TRANSPORT_STREAM,
                                 MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
    return ft_fail(error, "TLS: no random bits or no client settings");
  }
  mbedtls_ssl_conf_rng(&g_tls.settings, mbedtls_ctr_drbg_random,
                       &g_tls.random_bits);
  mbedtls_ssl_conf_authmode(&g_tls.settings, MBEDTLS_SSL_VERIFY_OPTIONAL);
  g_tls.is_ready = true;
  return 0;
}

static int send_to_socket(void* context, const unsigned char* bytes,
                          size_t length) {
  const qx_cli_connection* connection = context;
  ssize_t sent = send(connection->socket_descriptor, bytes, length, 0);
  if(sent >= 0) return (int)sent;
  if(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
    return MBEDTLS_ERR_SSL_WANT_WRITE;
  }
  return MBEDTLS_ERR_NET_SEND_FAILED;
}

static int receive_from_socket(void* context, unsigned char* bytes,
                               size_t capacity) {
  const qx_cli_connection* connection = context;
  ssize_t received = recv(connection->socket_descriptor, bytes, capacity, 0);
  if(received >= 0) return (int)received;
  if(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
    return MBEDTLS_ERR_SSL_WANT_READ;
  }
  return MBEDTLS_ERR_NET_RECV_FAILED;
}

static int32_t connect_one(const struct addrinfo* candidate,
                           uint32_t timeout_ms, qx_cli_stop_flag* stop_or_null,
                           int32_t* socket_descriptor) {
  int32_t descriptor = socket(candidate->ai_family, candidate->ai_socktype,
                              candidate->ai_protocol);
  if(descriptor < 0) return -1;
  int flags = fcntl(descriptor, F_GETFL, 0);
  if(flags < 0 || fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) != 0) {
    close(descriptor);
    return -1;
  }
  if(connect(descriptor, candidate->ai_addr, candidate->ai_addrlen) != 0) {
    int connect_error = 0;
    socklen_t error_length = sizeof connect_error;
    if(errno != EINPROGRESS ||
       wait_for_socket(descriptor, POLLOUT, timeout_ms, stop_or_null) !=
         SOCKET_READY ||
       getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &connect_error,
                  &error_length) != 0 ||
       connect_error != 0) {
      close(descriptor);
      return -1;
    }
  }
  *socket_descriptor = descriptor;
  return 0;
}

static int32_t connect_to_address(qx_cli_connection* connection,
                                  const qx_cli_address* address,
                                  uint32_t timeout_ms,
                                  qx_cli_stop_flag* stop_or_null,
                                  ft_err* error) {
  struct addrinfo wanted;
  memset(&wanted, 0, sizeof wanted);
  wanted.ai_family = AF_UNSPEC;
  wanted.ai_socktype = SOCK_STREAM;
  struct addrinfo* found = NULL;
  int lookup = getaddrinfo(address->host, address->port, &wanted, &found);
  if(lookup != 0) {
    return ft_fail(error, "%s: %s", address->host, gai_strerror(lookup));
  }
  int32_t result = -1;
  for(const struct addrinfo* candidate = found;
      candidate != NULL && result != 0; candidate = candidate->ai_next) {
    result = connect_one(candidate, timeout_ms, stop_or_null,
                         &connection->socket_descriptor);
  }
  freeaddrinfo(found);
  if(result != 0) {
    return ft_fail(error, "cannot connect to %s", address->authority);
  }
  return 0;
}

static int32_t wait_for_what_tls_wants(qx_cli_connection* connection, int code,
                                       uint32_t timeout_ms,
                                       qx_cli_stop_flag* stop_or_null,
                                       ft_err* error) {
  int16_t events = code == MBEDTLS_ERR_SSL_WANT_WRITE ? POLLOUT : POLLIN;
  switch(wait_for_socket(connection->socket_descriptor, events, timeout_ms,
                         stop_or_null)) {
    case SOCKET_READY:
      return 0;
    case SOCKET_TIMED_OUT:
      return ft_fail(error, "TLS: no answer in %u ms", (unsigned)timeout_ms);
    case SOCKET_STOPPED:
      return ft_fail(error, "stopped");
    case SOCKET_FAILED:
      return ft_fail(error, "TLS: the connection failed");
  }
  return -1;
}

static bool is_tls_waiting(int code) {
  return code == MBEDTLS_ERR_SSL_WANT_READ ||
         code == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static int32_t keep_certificate_fingerprint(qx_cli_connection* connection,
                                            ft_err* error) {
  const mbedtls_x509_crt* certificate =
    mbedtls_ssl_get_peer_cert(&connection->tls);
  if(certificate == NULL) return ft_fail(error, "TLS: no certificate");
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  ft_sha256(certificate->raw.p, certificate->raw.len, digest);
  ft_sha256_hex(digest, connection->certificate_fingerprint);
  return 0;
}

static int32_t set_up_tls(qx_cli_connection* connection,
                          const qx_cli_address* address, ft_err* error) {
  pthread_mutex_lock(&g_tls_lock);
  int32_t result = start_tls_settings(error);
  if(result == 0) {
    mbedtls_ssl_init(&connection->tls);
    connection->is_tls = true;
    if(mbedtls_ssl_setup(&connection->tls, &g_tls.settings) != 0 ||
       mbedtls_ssl_set_hostname(&connection->tls, address->host) != 0) {
      result = ft_fail(error, "TLS: cannot set up the connection");
    }
  }
  pthread_mutex_unlock(&g_tls_lock);
  return result;
}

static int handshake_step(qx_cli_connection* connection) {
  pthread_mutex_lock(&g_tls_lock);
  int code = mbedtls_ssl_handshake(&connection->tls);
  pthread_mutex_unlock(&g_tls_lock);
  return code;
}

static int32_t shake_hands(qx_cli_connection* connection,
                           const qx_cli_address* address, uint32_t timeout_ms,
                           qx_cli_stop_flag* stop_or_null, ft_err* error) {
  if(set_up_tls(connection, address, error) != 0) return -1;
  mbedtls_ssl_set_bio(&connection->tls, connection, send_to_socket,
                      receive_from_socket, NULL);
  uint64_t deadline_ms = now_ms() + timeout_ms;
  for(;;) {
    int code = handshake_step(connection);
    if(code == 0) break;
    uint64_t now = now_ms();
    if(is_tls_waiting(code) == false || now >= deadline_ms) {
      char reason[100];
      mbedtls_strerror(code, reason, sizeof reason);
      return ft_fail(error, "TLS handshake with %s failed: %s",
                     address->authority, reason);
    }
    if(wait_for_what_tls_wants(connection, code, (uint32_t)(deadline_ms - now),
                               stop_or_null, error) != 0) {
      return -1;
    }
  }
  return keep_certificate_fingerprint(connection, error);
}

int32_t qx_cli_connection_open(qx_cli_connection* connection,
                               const qx_cli_address* address,
                               uint32_t timeout_ms,
                               qx_cli_stop_flag* stop_or_null, ft_err* error) {
  memset(connection, 0, sizeof *connection);
  connection->socket_descriptor = NO_SOCKET;
  if(connect_to_address(connection, address, timeout_ms, stop_or_null, error) !=
     0) {
    return -1;
  }
  connection->is_open = true;
  if(address->is_tls &&
     shake_hands(connection, address, timeout_ms, stop_or_null, error) != 0) {
    qx_cli_connection_close(connection);
    return -1;
  }
  return 0;
}

static int32_t write_some(qx_cli_connection* connection, const uint8_t* bytes,
                          size_t length) {
  if(connection->is_tls) {
    pthread_mutex_lock(&g_tls_lock);
    int written = mbedtls_ssl_write(&connection->tls, bytes, length);
    pthread_mutex_unlock(&g_tls_lock);
    if(is_tls_waiting(written)) return 0;
    return written;
  }
  ssize_t sent = send(connection->socket_descriptor, bytes, length, 0);
  if(sent >= 0) return (int32_t)sent;
  if(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
  return -1;
}

int32_t qx_cli_connection_write_all(qx_cli_connection* connection,
                                    const uint8_t* bytes, size_t length,
                                    uint32_t timeout_ms, ft_err* error) {
  size_t at = 0;
  while(at < length) {
    int32_t written = write_some(connection, bytes + at, length - at);
    if(written < 0) return ft_fail(error, "the connection broke on sending");
    at += (size_t)written;
    if(written == 0 && wait_for_socket(connection->socket_descriptor, POLLOUT,
                                       timeout_ms, NULL) != SOCKET_READY) {
      return ft_fail(error, "could not send in %u ms", (unsigned)timeout_ms);
    }
  }
  return 0;
}

typedef enum read_try {
  READ_TRY_GOT_BYTES,
  READ_TRY_NOTHING_YET,
  READ_TRY_PEER_CLOSED,
  READ_TRY_FAILED
} read_try;

static read_try read_what_is_there(qx_cli_connection* connection,
                                   uint8_t* buffer, size_t capacity,
                                   size_t* read_bytes) {
  if(connection->is_tls) {
    pthread_mutex_lock(&g_tls_lock);
    int got = mbedtls_ssl_read(&connection->tls, buffer, capacity);
    pthread_mutex_unlock(&g_tls_lock);
    if(got > 0) {
      *read_bytes = (size_t)got;
      return READ_TRY_GOT_BYTES;
    }
    if(got == 0 || got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
      return READ_TRY_PEER_CLOSED;
    }
    if(is_tls_waiting(got) ||
       got == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
      return READ_TRY_NOTHING_YET;
    }
    return READ_TRY_FAILED;
  }
  ssize_t got = recv(connection->socket_descriptor, buffer, capacity, 0);
  if(got > 0) {
    *read_bytes = (size_t)got;
    return READ_TRY_GOT_BYTES;
  }
  if(got == 0) return READ_TRY_PEER_CLOSED;
  if(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
    return READ_TRY_NOTHING_YET;
  }
  return READ_TRY_FAILED;
}

static bool has_tls_bytes_waiting(qx_cli_connection* connection) {
  return connection->is_tls &&
         mbedtls_ssl_get_bytes_avail(&connection->tls) > 0;
}

qx_cli_read_result qx_cli_connection_read(qx_cli_connection* connection,
                                          uint8_t* buffer, size_t capacity,
                                          uint32_t idle_timeout_ms,
                                          qx_cli_stop_flag* stop_or_null,
                                          size_t* read_bytes, ft_err* error) {
  *read_bytes = 0;
  for(;;) {
    switch(read_what_is_there(connection, buffer, capacity, read_bytes)) {
      case READ_TRY_GOT_BYTES:
        return QX_CLI_READ_BYTES;
      case READ_TRY_PEER_CLOSED:
        return QX_CLI_READ_PEER_CLOSED;
      case READ_TRY_FAILED:
        ft_fail(error, "the connection broke");
        return QX_CLI_READ_FAILED;
      case READ_TRY_NOTHING_YET:
        break;
    }
    if(has_tls_bytes_waiting(connection)) continue;
    switch(wait_for_socket(connection->socket_descriptor, POLLIN,
                           idle_timeout_ms, stop_or_null)) {
      case SOCKET_READY:
        break;
      case SOCKET_STOPPED:
        return QX_CLI_READ_STOPPED;
      case SOCKET_TIMED_OUT:
        ft_fail(error, "nothing heard in %u ms", (unsigned)idle_timeout_ms);
        return QX_CLI_READ_TIMED_OUT;
      case SOCKET_FAILED:
        ft_fail(error, "the connection broke");
        return QX_CLI_READ_FAILED;
    }
  }
}

void qx_cli_connection_close(qx_cli_connection* connection) {
  if(connection->is_open == false) return;
  if(connection->is_tls) {
    pthread_mutex_lock(&g_tls_lock);
    mbedtls_ssl_close_notify(&connection->tls);
    mbedtls_ssl_free(&connection->tls);
    pthread_mutex_unlock(&g_tls_lock);
  }
  close(connection->socket_descriptor);
  connection->socket_descriptor = NO_SOCKET;
  connection->is_open = false;
  connection->is_tls = false;
}
