/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The USB bridge: the host's SCSI commands, sent over the USB serial
 * port in the wire format of sancho_bridge_wire.h (v1), run on the
 * scanner's bus by the initiator (sc_pico_scsi). The board is the
 * bus's initiator, ID 7; it never sends a command the host did not
 * ask for.
 *
 *   HELLO      firmware name, wire version, SCSI ID, caps, max data
 *   EXEC       one command, selection to bus free; autosense
 *   BUS_RESET  answered "unsupported" (the board has no RST driver)
 *   BOOTSEL    reboot into the RP2350's USB bootloader (UF2 drive)
 *   LOG        the firmware's log since the last LOG (sc_pico_log)
 *
 * Opening the port at 1200 baud also reboots into the bootloader. When
 * the host closes the port (DTR drops), its queued requests and unsent
 * replies are dropped: a gone program's commands never reach the
 * scanner. */
#ifndef SC_PICO_BRIDGE_H
#define SC_PICO_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_scsi.h"

/* Once at boot, after tusb_init: readies the SCSI bus as initiator. */
void sc_pico_bridge_setup(void);

/* Every pass of the main loop: serves one request once it is complete
 * (a long SCSI command keeps the loop here until it ends), and reboots
 * into the bootloader once a 1200-baud touch was seen. */
void sc_pico_bridge_poll(void);

/* What must keep running while the bridge waits (a busy target, a slow
 * USB reader): USB (tud_task), lwIP and the CYW43 driver, and the
 * watchdog. Called by the bridge itself and by the main loop. */
void sc_pico_bridge_serve_background(void);

/* The bus ops the bridge opened at setup (its idle hook serves the
 * background), for io_scsi_pico_start. NULL before setup. */
const sc_pico_scsi_bus_ops* sc_pico_bridge_get_bus(void);

/* true while a USB host has the port open (DTR): it may be driving the
 * scanner, so nothing else may */
bool sc_pico_bridge_is_host_connected(void);

/* Lends the bridge's one data buffer (SB_MAX_DATA, 64 KiB) to the
 * microcode step: a POST's file, the image of an upload. NULL when a
 * USB host has the port open, a request is being served, or the buffer
 * is lent already. While it is lent the bridge serves no request (they
 * wait in USB's buffers; a 1200-baud touch still reboots). */
uint8_t* sc_pico_bridge_lend_buffer(void);

/* Gives the buffer back: the bridge serves requests again. */
void sc_pico_bridge_return_buffer(void);

#endif
