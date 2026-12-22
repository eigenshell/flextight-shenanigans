/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_PLATFORM_H
#define SC_PICO_PLATFORM_H

#include "sc_platform.h"

#define SC_PICO_STATUS_FORMAT                                           \
  "heap free %u, stack core0 %u/%u core1 %u/%u, https %u, %u waiting, " \
  "%ld dBm, usb %s, scsi %s"

const sc_platform* sc_pico_platform(void);

#endif
