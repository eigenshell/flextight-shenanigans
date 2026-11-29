/* SPDX-License-Identifier: GPL-2.0-or-later */
/* TinyUSB for Sancho's Pico firmware: device mode, one CDC ACM serial
 * port (the bridge's wire, sancho_bridge_wire.h), full speed. The
 * descriptors are in sc_pico_usb.c. The SDK's tinyusb_device library
 * finds this file on the include path. */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

/* the RP2350 has one USB controller, port 0, device role */
#define CFG_TUSB_RHPORT0_MODE OPT_MODE_DEVICE
#define CFG_TUD_ENABLED 1
/* no RTOS: tud_task() runs on the main loop (the SDK's CMake sets the
 * same) */
#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS OPT_OS_PICO
#endif

/* control endpoint packets */
#define CFG_TUD_ENDPOINT0_SIZE 64

/* one serial port, nothing else */
#define CFG_TUD_CDC 1
#define CFG_TUD_MSC 0
#define CFG_TUD_HID 0
#define CFG_TUD_MIDI 0
#define CFG_TUD_VENDOR 0

/* The serial port's FIFOs. 4 KiB in: a host may queue several ReadExt
 * requests (36 bytes each), so the bus never waits for USB between
 * them. 4 KiB out: the reply loop refills it as USB drains it. */
/* the server firmware's port only prints the log: small buffers */
#ifdef SC_PICO_SERVER
#define CFG_TUD_CDC_RX_BUFSIZE 64
#define CFG_TUD_CDC_TX_BUFSIZE 512
#else
#define CFG_TUD_CDC_RX_BUFSIZE 4096
#define CFG_TUD_CDC_TX_BUFSIZE 4096
#endif
/* full-speed bulk packets */
#define CFG_TUD_CDC_EP_BUFSIZE 64

#endif
