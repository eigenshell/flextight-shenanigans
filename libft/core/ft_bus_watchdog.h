/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_BUS_WATCHDOG_H
#define FT_BUS_WATCHDOG_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_upload.h"

#define FT_BUS_WATCHDOG_IMAGE_BYTES \
  (FT_UPLOAD_CHUNK_BYTES * FT_UPLOAD_CHUNK_COUNT)
#define FT_BUS_WATCHDOG_TICKS_HOLDING_THE_BUS_WITHOUT_A_SCSI_INTERRUPT 65536u

bool ft_can_add_bus_watchdog(
  const uint8_t whole_image[FT_BUS_WATCHDOG_IMAGE_BYTES]);

bool ft_add_bus_watchdog_to_chunk(
  const uint8_t whole_image[FT_BUS_WATCHDOG_IMAGE_BYTES],
  uint32_t chunk_index_0_to_15, uint8_t chunk_code[FT_UPLOAD_CHUNK_BYTES]);

#endif
