/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IO_SCSI_PICO_H
#define IO_SCSI_PICO_H

#include <stdbool.h>
#include <stddef.h>

#include "sc_pico_scsi.h"

void io_scsi_pico_start(const sc_pico_scsi_bus_ops* clock_and_idle_bus_ops);

bool io_scsi_pico_take_a_new_wedge_text(char* out, size_t capacity);

size_t io_scsi_pico_write_command_counts(char* out, size_t capacity);

#endif
