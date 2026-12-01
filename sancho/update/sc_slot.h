/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SLOT_H
#define SC_SLOT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "sc_flash.h"

#define SC_SHA256_BYTES 32
#define SC_SLOT_RP2350_FLASH_PAGE_BYTES 256
#define SC_SLOT_PAGE_MAX SC_SLOT_RP2350_FLASH_PAGE_BYTES

typedef struct sc_sha256 {
  int32_t (*start)(void* context);
  int32_t (*add)(void* context, const uint8_t* data, uint32_t length);
  int32_t (*finish)(void* context, uint8_t digest[SC_SHA256_BYTES]);
  void* context;
} sc_sha256;

typedef struct sc_slot_writer {
  const sc_flash* slot;
  const sc_sha256* sha256;
  uint32_t image_bytes;
  uint8_t image_sha256[SC_SHA256_BYTES];
  uint32_t received_bytes;
  uint32_t read_back_bytes;
  bool is_reading_back;
  uint32_t programmed_bytes;
  uint32_t touched_bytes;
  union {
    uint8_t page_being_written[SC_SLOT_PAGE_MAX];
    uint8_t piece_being_read_back[SC_SLOT_PAGE_MAX];
  } bytes_of_the_phase;
  uint32_t page_fill_bytes;
} sc_slot_writer;

int32_t sc_slot_start(sc_slot_writer* writer,
                      const sc_flash* slot_outliving_the_write,
                      const sc_sha256* sha256_used_only_by_the_write,
                      uint32_t image_bytes,
                      const uint8_t signed_image_sha256[SC_SHA256_BYTES],
                      ft_err* error);

int32_t sc_slot_add(sc_slot_writer* writer, const uint8_t* data,
                    uint32_t length, ft_err* error);

int32_t sc_slot_finish(sc_slot_writer* writer, ft_err* error);

typedef enum sc_slot_progress {
  SC_SLOT_MORE,
  SC_SLOT_DONE,
  SC_SLOT_FAILED
} sc_slot_progress;

sc_slot_progress sc_slot_read_back(sc_slot_writer* writer,
                                   uint32_t max_bytes_this_call, ft_err* error);

void sc_slot_abort(sc_slot_writer* writer);

#endif
