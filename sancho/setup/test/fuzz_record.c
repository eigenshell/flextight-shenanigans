/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "flash_ram.h"
#include "fuzz_require.h"
#include "sc_record.h"

#define RECORD_COPY_BYTES FLASH_RAM_SECTOR
#define RECORD_COPIES 2
#define RECORD_REGION_BYTES (RECORD_COPIES * RECORD_COPY_BYTES)

static flash_ram g_ram;
static sc_flash g_flash;
static uint8_t g_payload[RECORD_COPY_BYTES];
static uint8_t g_payload_again[RECORD_COPY_BYTES];

static void check_found_record_round_trips(const sc_record* record,
                                           uint32_t payload_bytes) {
  uint32_t located_offset = 0;
  uint32_t located_bytes = 0;
  fuzz_require(sc_record_locate(record, &located_offset, &located_bytes) ==
                 SC_RECORD_FOUND,
               "a record read finds is also located");
  fuzz_require(located_bytes == payload_bytes,
               "locate and read agree on the payload's size");
  fuzz_require(located_offset + located_bytes <= RECORD_REGION_BYTES,
               "a located payload lies inside the record's copies");
  fuzz_require(sc_record_write(record, g_payload, payload_bytes) == 0,
               "a payload read back can be written again");
  uint32_t bytes_again = 0;
  fuzz_require(sc_record_read(record, g_payload_again, sizeof g_payload_again,
                              &bytes_again) == SC_RECORD_FOUND,
               "a rewritten record is found");
  fuzz_require(bytes_again == payload_bytes &&
                 memcmp(g_payload, g_payload_again, payload_bytes) == 0,
               "a rewritten record reads back the same bytes");
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  flash_ram_init(&g_ram, &g_flash);
  size_t landed = size < RECORD_REGION_BYTES ? size : RECORD_REGION_BYTES;
  memcpy(g_ram.bytes, data, landed);
  sc_record record = {&g_flash, 0, RECORD_COPY_BYTES};
  uint32_t payload_bytes = 0;
  switch(sc_record_read(&record, g_payload, sizeof g_payload, &payload_bytes)) {
    case SC_RECORD_FOUND:
      fuzz_require(payload_bytes <= sc_record_capacity(&record),
                   "a found payload fits the record's capacity");
      check_found_record_round_trips(&record, payload_bytes);
      break;
    case SC_RECORD_EMPTY: {
      uint32_t offset = 1;
      uint32_t bytes = 1;
      fuzz_require(
        sc_record_locate(&record, &offset, &bytes) == SC_RECORD_EMPTY &&
          offset == 0 &&
          bytes == 0,
        "an empty record is located as empty, both zero");
    } break;
    case SC_RECORD_FAILED:
      break;
  }
  return 0;
}
