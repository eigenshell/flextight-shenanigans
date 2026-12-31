/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_store.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_api.h"
#include "sc_app.h"
#include "sc_flash.h"
#include "sc_pico_flash.h"
#include "sc_record.h"

static sc_flash store_flash, data_flash;

typedef struct place {
  const char* name;
  const sc_flash* flash;
  uint32_t offset;
  uint32_t copy_bytes;
} place;

static const place places[] = {
  {"focus.txt", &store_flash, 0x14000u, 0x2000u},
  {"dmax.txt", &store_flash, 0x18000u, 0x2000u},
  {"tls", &store_flash, 0x1C000u, 0x1000u},
  {SC_API_WEDGE_RECORD_NAME, &store_flash, 0x1E000u, 0x1000u},
  {"faulty.txt", &data_flash, SC_APP_MICROCODE_END, 0x2000u},
  {"darklevels", &data_flash, SC_APP_MICROCODE_END + 0x4000u, 0x4000u},
};

#define PLACE_COUNT (sizeof places / sizeof places[0])

typedef char wedge_place_ends_inside_store_partition
  [0x1E000u + 2u * 0x1000u <= SC_PICO_STORE_PARTITION_BYTES ? 1 : -1];
typedef char dark_levels_place_ends_inside_data_partition
  [SC_APP_MICROCODE_END + 0xC000u <= SC_PICO_DATA_PARTITION_BYTES ? 1 : -1];

static bool is_open;
static const sc_record focus_map_of_older_firmware = {&store_flash, 0, 0xA000};

static bool find_place(const char* name, sc_record* record) {
  for(size_t index = 0; index < PLACE_COUNT; index++) {
    if(strcmp(places[index].name, name) != 0) continue;
    record->flash = places[index].flash;
    record->offset = places[index].offset;
    record->copy_bytes = places[index].copy_bytes;
    return true;
  }
  return false;
}

int32_t sc_pico_store_open(void) {
  is_open = sc_pico_flash_open_store(&store_flash) == 0 &&
            sc_pico_flash_open_data_partition(&data_flash) == 0;
  if(is_open) sc_record_wipe_if_stored(&focus_map_of_older_firmware);
  return is_open ? 0 : -1;
}

const uint8_t* sc_pico_store_find(const char* name, uint32_t* length) {
  sc_record record;
  uint32_t at = 0;
  *length = 0;
  if(is_open == false || find_place(name, &record) == false) return NULL;
  if(sc_record_locate(&record, &at, length) != SC_RECORD_FOUND) return NULL;
  return sc_pico_flash_mapped_address(record.flash, at);
}

int32_t sc_pico_store_write_pausing_core1(const char* name,
                                          const uint8_t* bytes, size_t length) {
  sc_record record;
  if(is_open == false || find_place(name, &record) == false) return -1;
  if(length > sc_record_capacity(&record)) return -1;
  return sc_record_write(&record, bytes, (uint32_t)length);
}
