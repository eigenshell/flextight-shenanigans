/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_microcode_store.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_microcode.h"
#include "sc_record.h"

static sc_record make_record(const sc_flash* flash) {
  sc_record record;
  record.flash = flash;
  record.offset = SC_MICROCODE_STORE_OFFSET;
  record.copy_bytes = SC_MICROCODE_STORE_COPY_BYTES;
  return record;
}

static void write_unverified_mark(
  const char sha256[FT_SHA256_HEX_BYTES],
  uint8_t mark_out[SC_MICROCODE_UNVERIFIED_MARK_BYTES]) {
  const size_t start_bytes = sizeof SC_MICROCODE_UNVERIFIED_MARK_START - 1;
  memcpy(mark_out, SC_MICROCODE_UNVERIFIED_MARK_START, start_bytes);
  memcpy(mark_out + start_bytes, sha256, FT_SHA256_HEX_BYTES - 1);
}

sc_microcode_saved sc_microcode_store_save(
  const sc_flash* flash, const uint8_t* image, uint32_t length,
  const ft_microcode_entry* known, uint32_t known_count,
  bool is_unverified_accepted, ft_microcode_match* match_out) {
  *match_out = ft_check_microcode(image, length, known, known_count);
  sc_record record = make_record(flash);
  if(match_out->result == FT_MICROCODE_OK) {
    if(sc_record_write(&record, image, length) != 0)
      return SC_MICROCODE_SAVE_FAILED;
    return SC_MICROCODE_SAVED;
  }
  if(match_out->result != FT_MICROCODE_UNKNOWN ||
     is_unverified_accepted == false)
    return SC_MICROCODE_SAVE_REFUSED;
  uint8_t mark[SC_MICROCODE_UNVERIFIED_MARK_BYTES];
  write_unverified_mark(match_out->sha256, mark);
  if(sc_record_write_in_two(&record, image, FT_MICROCODE_BYTES, mark,
                            sizeof mark) != 0)
    return SC_MICROCODE_SAVE_FAILED;
  return SC_MICROCODE_SAVED;
}

sc_microcode_loaded sc_microcode_store_judge(const uint8_t* payload_image_first,
                                             uint32_t payload_bytes,
                                             const ft_microcode_entry* known,
                                             uint32_t known_count,
                                             ft_microcode_match* match_out) {
  bool is_plain = payload_bytes == FT_MICROCODE_BYTES;
  bool is_marked = payload_bytes == SC_MICROCODE_STORE_PAYLOAD_MAX;
  if(is_plain == false && is_marked == false) {
    memset(match_out, 0, sizeof *match_out);
    return SC_MICROCODE_REJECTED;
  }
  *match_out = ft_check_microcode(payload_image_first, FT_MICROCODE_BYTES,
                                  known, known_count);
  if(match_out->result == FT_MICROCODE_OK) return SC_MICROCODE_LOADED;
  if(is_marked == false || match_out->result != FT_MICROCODE_UNKNOWN)
    return SC_MICROCODE_REJECTED;
  uint8_t mark[SC_MICROCODE_UNVERIFIED_MARK_BYTES];
  write_unverified_mark(match_out->sha256, mark);
  if(memcmp(payload_image_first + FT_MICROCODE_BYTES, mark, sizeof mark) != 0)
    return SC_MICROCODE_REJECTED;
  return SC_MICROCODE_LOADED_UNVERIFIED;
}

sc_microcode_loaded sc_microcode_store_load(
  const sc_flash* flash,
  uint8_t payload_out_image_first[SC_MICROCODE_STORE_PAYLOAD_MAX],
  const ft_microcode_entry* known, uint32_t known_count,
  ft_microcode_match* match_out) {
  memset(match_out, 0, sizeof *match_out);
  sc_record record = make_record(flash);
  uint32_t length = 0;
  switch(sc_record_read(&record, payload_out_image_first,
                        SC_MICROCODE_STORE_PAYLOAD_MAX, &length)) {
    case SC_RECORD_FOUND:
      break;
    case SC_RECORD_EMPTY:
      return SC_MICROCODE_NONE;
    case SC_RECORD_FAILED:
      return SC_MICROCODE_LOAD_FAILED;
  }
  return sc_microcode_store_judge(payload_out_image_first, length, known,
                                  known_count, match_out);
}

int32_t sc_microcode_store_wipe(const sc_flash* flash) {
  sc_record record = make_record(flash);
  return sc_record_wipe(&record);
}
