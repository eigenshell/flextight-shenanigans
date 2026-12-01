/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_BRIDGE_H
#define SC_PICO_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_buffer.h"
#include "sc_pico_scsi.h"

void sc_pico_bridge_setup_as_initiator(void);

void sc_pico_bridge_serve_next_request(void);

void sc_pico_bridge_serve_usb_wifi_and_watchdog(void);

const sc_pico_scsi_bus_ops* sc_pico_bridge_get_bus_ops(void);

bool sc_pico_bridge_is_usb_host_connected(void);

uint8_t* sc_pico_bridge_lend_buffer_unless_a_usb_host_has_the_port(
  sc_pico_buffer_owner borrower);

#endif
