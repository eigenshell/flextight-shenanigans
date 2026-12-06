/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_NET_POSIX_H
#define FTWEBD_NET_POSIX_H

#include <stdint.h>

#include "sc_net.h"

typedef struct net_posix {
  int listening_nonblocking_fd;
} net_posix;

sc_net net_posix_interface(net_posix* net_outliving_the_interface);

int net_posix_fd_of(sc_net_handle handle);

int32_t net_posix_open_wake_pipe(void);

void net_posix_wake_hook(void* unused_context);

int net_posix_wake_fd(void);

void net_posix_drain_wake(void);

#endif
