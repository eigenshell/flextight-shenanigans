/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_BRIDGE_H
#define SC_PICO_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_scsi.h"

void sc_pico_bridge_setup_as_initiator(void);

void sc_pico_bridge_serve_next_request(void);

void sc_pico_bridge_serve_usb_wifi_and_watchdog(void);

const sc_pico_scsi_bus_ops* sc_pico_bridge_get_bus_ops(void);

bool sc_pico_bridge_is_usb_host_connected(void);

/* Lends the bridge's one data buffer (SB_MAX_DATA, 64 KiB) to the
 * microcode step: a POST's file, the image of an upload. NULL when a
 * USB host has the port open, a request is being served, or the buffer
 * is lent already. While it is lent the bridge serves no request (they
 * wait in USB's buffers; a 1200-baud touch still reboots). */
uint8_t* sc_pico_bridge_lend_buffer(void);

void sc_pico_bridge_return_buffer(void);

#endif
