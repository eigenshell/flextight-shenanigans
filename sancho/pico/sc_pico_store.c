/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_store.h */
#include "sc_pico_store.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_flash.h"
#include "sc_pico_flash.h"
#include "sc_record.h"

/* One record's place (the table in sc_pico_store.h). */
typedef struct place {
  const char* name;
  uint32_t offset;
  uint32_t copy_bytes;
} place;

static const place places[] = {
  {"focusmap", 0x00000u, 0xA000u},
  {"focus.txt", 0x14000u, 0x2000u},
  {"dmax.txt", 0x18000u, 0x2000u},
  {"tls", 0x1C000u, 0x1000u},
};

#define PLACE_COUNT (sizeof places / sizeof places[0])

/* the last place ends inside the region */
typedef char
  places_fit[0x1C000u + 2u * 0x1000u <= SC_PICO_STORE_PARTITION_BYTES ? 1 : -1];

static sc_flash store_flash;
static bool is_open;

static bool find_place(const char* name, sc_record* record) {
  for(size_t index = 0; index < PLACE_COUNT; index++) {
    if(strcmp(places[index].name, name) != 0) continue;
    record->flash = &store_flash;
    record->offset = places[index].offset;
    record->copy_bytes = places[index].copy_bytes;
    return true;
  }
  return false;
}

int32_t sc_pico_store_open(void) {
  is_open = sc_pico_flash_open_store(&store_flash) == 0;
  return is_open ? 0 : -1;
}

const uint8_t* sc_pico_store_find(const char* name, uint32_t* length) {
  sc_record record;
  uint32_t at = 0;
  *length = 0;
  if(is_open == false || find_place(name, &record) == false) return NULL;
  if(sc_record_locate(&record, &at, length) != SC_RECORD_FOUND) return NULL;
  return sc_pico_flash_mapped(&store_flash, at);
}

int32_t sc_pico_store_write(const char* name, const uint8_t* bytes,
                            size_t length) {
  sc_record record;
  if(is_open == false || find_place(name, &record) == false) return -1;
  if(length > sc_record_capacity(&record)) return -1;
  /* safe: under the record's capacity, a few KiB */
  return sc_record_write(&record, bytes, (uint32_t)length);
}

uint32_t sc_pico_store_capacity(const char* name) {
  sc_record record;
  if(find_place(name, &record) == false) return 0;
  return sc_record_capacity(&record);
}
