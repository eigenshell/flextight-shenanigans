/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "net_windows.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_net.h"

#define WINSOCK_2_2 MAKEWORD(2, 2)
#define ONE_BYTE 1
#define NO_LOCAL_IPV4 0
#define WAKE_DRAIN_BYTES 64
#define MS_PER_SECOND 1000
#define SEND_AT_MOST_BYTES_PER_CALL INT32_MAX

typedef char
  a_socket_fits_a_handle[sizeof(SOCKET) <= sizeof(sc_net_handle) ? 1 : -1];

static SOCKET g_wake = INVALID_SOCKET;

int32_t net_windows_start_winsock(void) {
  WSADATA started;
  return WSAStartup(WINSOCK_2_2, &started) == 0 ? 0 : -1;
}

uintptr_t net_windows_socket_of(sc_net_handle handle) {
  return (uintptr_t)handle;
}

static SOCKET socket_of(sc_net_handle handle) { return (SOCKET)handle; }

static int32_t count_or_broken(int count) {
  if(count < 0) return -1;
  return (int32_t)count;
}

static int32_t again_or_broken(void) {
  return WSAGetLastError() == WSAEWOULDBLOCK ? SC_NET_AGAIN : -1;
}

static int length_windows_takes(size_t n) {
  return n > SEND_AT_MOST_BYTES_PER_CALL ? SEND_AT_MOST_BYTES_PER_CALL : (int)n;
}

static int32_t make_nonblocking(SOCKET s) {
  u_long is_nonblocking = 1;
  return ioctlsocket(s, FIONBIO, &is_nonblocking) == 0 ? 0 : -1;
}

static void send_replies_without_nagle_delay(SOCKET s) {
  BOOL yes = TRUE;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&yes, sizeof yes);
}

static void keep_from_child_processes(SOCKET s) {
  SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
}

static bool take_accepted_or_false(void* context, sc_net_handle* handle_out) {
  const net_windows* net = context;
  SOCKET accepted =
    accept((SOCKET)net->listening_nonblocking_socket, NULL, NULL);
  if(accepted == INVALID_SOCKET) return false;
  if(make_nonblocking(accepted) != 0) {
    closesocket(accepted);
    return false;
  }
  keep_from_child_processes(accepted);
  send_replies_without_nagle_delay(accepted);
  *handle_out = (sc_net_handle)accepted;
  return true;
}

static int32_t peek_first_byte(void* context, sc_net_handle handle,
                               uint8_t* byte_out) {
  (void)context;
  int got = recv(socket_of(handle), (char*)byte_out, ONE_BYTE, MSG_PEEK);
  if(got != SOCKET_ERROR) return count_or_broken(got);
  return again_or_broken();
}

static int32_t receive(void* context, sc_net_handle handle, uint8_t* bytes,
                       size_t n) {
  (void)context;
  int got = recv(socket_of(handle), (char*)bytes, length_windows_takes(n), 0);
  if(got != SOCKET_ERROR) return count_or_broken(got);
  return again_or_broken();
}

static int32_t send_bytes(void* context, sc_net_handle handle,
                          const uint8_t* bytes, size_t n) {
  (void)context;
  int sent =
    send(socket_of(handle), (const char*)bytes, length_windows_takes(n), 0);
  if(sent != SOCKET_ERROR) return count_or_broken(sent);
  return again_or_broken();
}

static DWORD whole_seconds_at_least(uint32_t ms) {
  return (DWORD)((ms + MS_PER_SECOND - 1) / MS_PER_SECOND);
}

static void break_after_unacknowledged_ms(void* context, sc_net_handle handle,
                                          uint32_t ms) {
  (void)context;
  DWORD seconds = whole_seconds_at_least(ms);
  setsockopt(socket_of(handle), IPPROTO_TCP, TCP_MAXRT, (const char*)&seconds,
             sizeof seconds);
}

static uint32_t local_ipv4_network_order(void* context, sc_net_handle handle) {
  (void)context;
  struct sockaddr_in local;
  int length = sizeof local;
  memset(&local, 0, sizeof local);
  if(getsockname(socket_of(handle), (struct sockaddr*)&local, &length) != 0 ||
     local.sin_family != AF_INET) {
    return NO_LOCAL_IPV4;
  }
  return local.sin_addr.s_addr;
}

static void flush_nothing_windows_sends_at_once(void* context,
                                                sc_net_handle handle) {
  (void)context;
  (void)handle;
}

static void close_the_socket(void* context, sc_net_handle handle,
                             bool is_graceful) {
  (void)context;
  (void)is_graceful;
  closesocket(socket_of(handle));
}

sc_net net_windows_interface(net_windows* net_outliving_the_interface) {
  sc_net interface = {
    .context = net_outliving_the_interface,
    .take_accepted_or_false = take_accepted_or_false,
    .peek_first_byte = peek_first_byte,
    .receive = receive,
    .send = send_bytes,
    .set_unacknowledged_data_timeout = break_after_unacknowledged_ms,
    .local_ipv4_network_order = local_ipv4_network_order,
    .flush = flush_nothing_windows_sends_at_once,
    .close = close_the_socket,
  };
  return interface;
}

static int32_t connect_to_itself_on_loopback(SOCKET s) {
  struct sockaddr_in address;
  memset(&address, 0, sizeof address);
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  int length = sizeof address;
  if(bind(s, (struct sockaddr*)&address, sizeof address) != 0 ||
     getsockname(s, (struct sockaddr*)&address, &length) != 0 ||
     connect(s, (struct sockaddr*)&address, sizeof address) != 0)
    return -1;
  return 0;
}

int32_t net_windows_open_wake_socket(void) {
  g_wake = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if(g_wake == INVALID_SOCKET) return -1;
  if(connect_to_itself_on_loopback(g_wake) != 0 ||
     make_nonblocking(g_wake) != 0) {
    closesocket(g_wake);
    g_wake = INVALID_SOCKET;
    return -1;
  }
  keep_from_child_processes(g_wake);
  return 0;
}

void net_windows_wake_hook(void* unused_context) {
  (void)unused_context;
  char byte = 1;
  int ignored_a_full_buffer_is_woken_already =
    send(g_wake, &byte, sizeof byte, 0);
  (void)ignored_a_full_buffer_is_woken_already;
}

uintptr_t net_windows_wake_socket(void) { return (uintptr_t)g_wake; }

void net_windows_drain_wake(void) {
  char bytes[WAKE_DRAIN_BYTES];
  while(recv(g_wake, bytes, sizeof bytes, 0) > 0) {
  }
}
