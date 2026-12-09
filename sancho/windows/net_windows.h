/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NET_WINDOWS_H
#define NET_WINDOWS_H

#include <stdint.h>

#include "sc_net.h"

typedef struct net_windows {
  uintptr_t listening_nonblocking_socket;
} net_windows;

int32_t net_windows_start_winsock(void);

sc_net net_windows_interface(net_windows* net_outliving_the_interface);

uintptr_t net_windows_socket_of(sc_net_handle handle);

int32_t net_windows_open_wake_socket(void);

void net_windows_wake_hook(void* unused_context);

uintptr_t net_windows_wake_socket(void);

void net_windows_drain_wake(void);

#endif
