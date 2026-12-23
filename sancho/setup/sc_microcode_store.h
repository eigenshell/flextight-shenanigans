/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_STORE_H
#define SC_MICROCODE_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_microcode.h"
#include "ft_sha256.h"
#include "sc_flash.h"
#include "sc_record.h"

#define SC_MICROCODE_STORE_OFFSET 0x10000u
#define SC_MICROCODE_STORE_COPY_BYTES 0x11000u
#define SC_MICROCODE_STORE_COPIES 2u
#define SC_MICROCODE_STORE_END \
  (SC_MICROCODE_STORE_OFFSET + \
   SC_MICROCODE_STORE_COPIES * SC_MICROCODE_STORE_COPY_BYTES)
#define SC_MICROCODE_UNVERIFIED_MARK_START \
  "unverified microcode accepted, sha256 "
#define SC_MICROCODE_UNVERIFIED_MARK_BYTES \
  (sizeof SC_MICROCODE_UNVERIFIED_MARK_START - 1 + FT_SHA256_HEX_BYTES - 1)
#define SC_MICROCODE_STORE_PAYLOAD_MAX \
  (FT_MICROCODE_BYTES + SC_MICROCODE_UNVERIFIED_MARK_BYTES)

typedef enum sc_microcode_saved {
  SC_MICROCODE_SAVED,
  SC_MICROCODE_SAVE_REFUSED,
  SC_MICROCODE_SAVE_FAILED
} sc_microcode_saved;

typedef struct sc_microcode_store_writer {
  sc_record_writer record;
  ft_sha256_state sha256;
  uint32_t received_bytes;
  const ft_microcode_entry* known;
  uint32_t known_count;
  bool is_unverified_accepted;
  bool is_open;
} sc_microcode_store_writer;

typedef enum sc_microcode_loaded {
  SC_MICROCODE_LOADED,
  SC_MICROCODE_LOADED_UNVERIFIED,
  SC_MICROCODE_NONE,
  SC_MICROCODE_REJECTED,
  SC_MICROCODE_LOAD_FAILED
} sc_microcode_loaded;

sc_microcode_saved sc_microcode_store_save(
  const sc_flash* flash, const uint8_t* image, uint32_t length,
  const ft_microcode_entry* known, uint32_t known_count,
  bool is_unverified_accepted, ft_microcode_match* match_out);

int32_t sc_microcode_store_save_start(sc_microcode_store_writer* writer,
                                      const sc_flash* flash,
                                      const ft_microcode_entry* known,
                                      uint32_t known_count,
                                      bool is_unverified_accepted);

void sc_microcode_store_save_add(sc_microcode_store_writer* writer,
                                 const uint8_t* bytes, uint32_t length);

sc_microcode_saved sc_microcode_store_save_finish(
  sc_microcode_store_writer* writer, ft_microcode_match* match_out);

void sc_microcode_store_save_abort(sc_microcode_store_writer* writer);

sc_microcode_loaded sc_microcode_store_load(
  const sc_flash* flash,
  uint8_t payload_out_image_first[SC_MICROCODE_STORE_PAYLOAD_MAX],
  const ft_microcode_entry* known, uint32_t known_count,
  ft_microcode_match* match_out);

sc_microcode_loaded sc_microcode_store_judge(const uint8_t* payload_image_first,
                                             uint32_t payload_bytes,
                                             const ft_microcode_entry* known,
                                             uint32_t known_count,
                                             ft_microcode_match* match_out);

int32_t sc_microcode_store_wipe(const sc_flash* flash);

#endif
