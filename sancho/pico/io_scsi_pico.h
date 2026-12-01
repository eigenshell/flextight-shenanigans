/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IO_SCSI_PICO_H
#define IO_SCSI_PICO_H

#include "sc_pico_scsi.h"

void io_scsi_pico_start(const sc_pico_scsi_bus_ops* clock_and_idle_bus_ops);

#endif
