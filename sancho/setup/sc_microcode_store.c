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

sc_microcode_saved sc_microcode_store_save(const sc_flash* flash,
                                           const uint8_t* image,
                                           uint32_t length,
                                           const ft_microcode_entry* known,
                                           uint32_t known_count,
                                           ft_microcode_match* match_out) {
  *match_out = ft_check_microcode(image, length, known, known_count);
  if(match_out->result != FT_MICROCODE_OK) return SC_MICROCODE_SAVE_REFUSED;
  sc_record record = make_record(flash);
  if(sc_record_write(&record, image, length) != 0)
    return SC_MICROCODE_SAVE_FAILED;
  return SC_MICROCODE_SAVED;
}

sc_microcode_loaded sc_microcode_store_load(
  const sc_flash* flash, uint8_t image_out_if_loaded[FT_MICROCODE_BYTES],
  const ft_microcode_entry* known, uint32_t known_count,
  ft_microcode_match* match_out) {
  memset(match_out, 0, sizeof *match_out);
  sc_record record = make_record(flash);
  uint32_t length = 0;
  switch(
    sc_record_read(&record, image_out_if_loaded, FT_MICROCODE_BYTES, &length)) {
    case SC_RECORD_FOUND:
      break;
    case SC_RECORD_EMPTY:
      return SC_MICROCODE_NONE;
    case SC_RECORD_FAILED:
      return SC_MICROCODE_LOAD_FAILED;
  }
  *match_out =
    ft_check_microcode(image_out_if_loaded, length, known, known_count);
  if(match_out->result != FT_MICROCODE_OK) return SC_MICROCODE_REJECTED;
  return SC_MICROCODE_LOADED;
}

int32_t sc_microcode_store_wipe(const sc_flash* flash) {
  sc_record record = make_record(flash);
  return sc_record_wipe(&record);
}
