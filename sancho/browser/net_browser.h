/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NET_BROWSER_H
#define NET_BROWSER_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_net.h"

#define NET_BROWSER_CONNECTIONS_MAX 64

sc_net net_browser_interface(void);

void net_browser_start_serving(void);

bool net_browser_is_ready(sc_net_handle handle, bool wants_read,
                          bool wants_write);

int32_t ftwebd_browser_connection_open(void);

uint8_t* ftwebd_browser_connection_input_space(int32_t id,
                                               uint32_t length_bytes);

void ftwebd_browser_connection_input_added(int32_t id, uint32_t length_bytes);

void ftwebd_browser_connection_close(int32_t id);

#endif
