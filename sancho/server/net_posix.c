/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "net_posix.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "sc_net.h"

#define SEND_FLAGS (MSG_NOSIGNAL | MSG_DONTWAIT)
#define PEEK_FLAGS (MSG_PEEK | MSG_DONTWAIT)
#define ONE_BYTE 1
#define NO_LOCAL_IPV4 0
#define WAKE_READ_END 0
#define WAKE_WRITE_END 1
#define WAKE_PIPE_ENDS 2
#define WAKE_DRAIN_BYTES 64

typedef char an_fd_fits_a_handle[sizeof(int) <= sizeof(sc_net_handle) ? 1 : -1];

static int g_wake[WAKE_PIPE_ENDS] = {-1, -1};

int net_posix_fd_of(sc_net_handle handle) { return (int)handle; }

static sc_net_handle handle_of_an_accepted_fd(int non_negative_fd) {
  return (sc_net_handle)non_negative_fd;
}

static int32_t count_or_broken(ssize_t count) {
  if(count > INT32_MAX) return -1;
  return (int32_t)count;
}

static int32_t again_or_broken(void) {
  return errno == EAGAIN || errno == EWOULDBLOCK ? SC_NET_AGAIN : -1;
}

static void send_replies_without_nagle_delay(int fd) {
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}

static int accept_nonblocking(int listening_fd) {
#if defined(__linux__) && defined(SOCK_NONBLOCK)
  return accept4(listening_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
  int fd = accept(listening_fd, NULL, NULL);
  if(fd >= 0) {
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
  }
  return fd;
#endif
}

static bool is_worth_another_accept(int error) {
  return error == EINTR || error == ECONNABORTED;
}

static bool take_accepted_or_false(void* context, sc_net_handle* handle_out) {
  const net_posix* net = context;
  int fd;
  do {
    fd = accept_nonblocking(net->listening_nonblocking_fd);
  } while(fd < 0 && is_worth_another_accept(errno));
  if(fd < 0) return false;
  send_replies_without_nagle_delay(fd);
  *handle_out = handle_of_an_accepted_fd(fd);
  return true;
}

static int32_t peek_first_byte(void* context, sc_net_handle handle,
                               uint8_t* byte_out) {
  (void)context;
  ssize_t got;
  do {
    got = recv(net_posix_fd_of(handle), byte_out, ONE_BYTE, PEEK_FLAGS);
  } while(got < 0 && errno == EINTR);
  if(got >= 0) return count_or_broken(got);
  return again_or_broken();
}

static int32_t receive(void* context, sc_net_handle handle, uint8_t* bytes,
                       size_t n) {
  (void)context;
  ssize_t got;
  do {
    got = recv(net_posix_fd_of(handle), bytes, n, MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  if(got >= 0) return count_or_broken(got);
  return again_or_broken();
}

static int32_t send_bytes(void* context, sc_net_handle handle,
                          const uint8_t* bytes, size_t n) {
  (void)context;
  ssize_t sent;
  do {
    sent = send(net_posix_fd_of(handle), bytes, n, SEND_FLAGS);
  } while(sent < 0 && errno == EINTR);
  if(sent >= 0) return count_or_broken(sent);
  return again_or_broken();
}

static void break_after_unacknowledged_ms(void* context, sc_net_handle handle,
                                          uint32_t ms) {
  (void)context;
#ifdef TCP_USER_TIMEOUT
  unsigned int value = ms;
  setsockopt(net_posix_fd_of(handle), IPPROTO_TCP, TCP_USER_TIMEOUT, &value,
             sizeof value);
#else
  (void)handle;
  (void)ms;
#endif
}

static uint32_t local_ipv4_network_order(void* context, sc_net_handle handle) {
  (void)context;
  struct sockaddr_in local;
  socklen_t length = sizeof local;
  memset(&local, 0, sizeof local);
  if(getsockname(net_posix_fd_of(handle), (struct sockaddr*)&local, &length) !=
       0 ||
     local.sin_family != AF_INET) {
    return NO_LOCAL_IPV4;
  }
  return local.sin_addr.s_addr;
}

static void flush_nothing_the_kernel_sends_at_once(void* context,
                                                   sc_net_handle handle) {
  (void)context;
  (void)handle;
}

static void close_the_socket(void* context, sc_net_handle handle,
                             bool is_graceful) {
  (void)context;
  (void)is_graceful;
  close(net_posix_fd_of(handle));
}

sc_net net_posix_interface(net_posix* net_outliving_the_interface) {
  sc_net interface = {
    .context = net_outliving_the_interface,
    .take_accepted_or_false = take_accepted_or_false,
    .peek_first_byte = peek_first_byte,
    .receive = receive,
    .send = send_bytes,
    .set_unacknowledged_data_timeout = break_after_unacknowledged_ms,
    .local_ipv4_network_order = local_ipv4_network_order,
    .flush = flush_nothing_the_kernel_sends_at_once,
    .close = close_the_socket,
  };
  return interface;
}

int32_t net_posix_open_wake_pipe(void) {
  if(pipe(g_wake) != 0) return -1;
  for(int end = 0; end < WAKE_PIPE_ENDS; end++) {
    int flags = fcntl(g_wake[end], F_GETFL);
    if(flags < 0 || fcntl(g_wake[end], F_SETFL, flags | O_NONBLOCK) != 0)
      return -1;
    fcntl(g_wake[end], F_SETFD, FD_CLOEXEC);
  }
  return 0;
}

void net_posix_wake_hook(void* unused_context) {
  (void)unused_context;
  char byte = 1;
  ssize_t ignored_a_full_pipe_is_woken_already =
    write(g_wake[WAKE_WRITE_END], &byte, sizeof byte);
  (void)ignored_a_full_pipe_is_woken_already;
}

int net_posix_wake_fd(void) { return g_wake[WAKE_READ_END]; }

void net_posix_drain_wake(void) {
  char bytes[WAKE_DRAIN_BYTES];
  while(read(g_wake[WAKE_READ_END], bytes, sizeof bytes) > 0) {
  }
}
