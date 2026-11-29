/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_flash.h"

#include <hardware/flash.h>
#include <hardware/regs/addressmap.h>
#include <hardware/sync.h>
#include <pico/flash.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SECTOR_BYTES FLASH_SECTOR_SIZE
#define PAGE_BYTES FLASH_PAGE_SIZE
/* flash_safe_execute's wait for the other core to pause */
#define SAFE_ZONE_TIMEOUT_MS 100
/* JEDEC "read identification": manufacturer, memory type, capacity */
#define JEDEC_READ_ID 0x9Fu
/* the capacity byte is log2 of the chip's bytes (0x16: 4 MB); larger
 * than this cannot be a real part */
#define JEDEC_CAPACITY_MAX 31u

/* One page on its way to the chip. flash_range_program reads its source
 * while XIP is down, so the source must be RAM: every page is copied
 * here first, whatever the caller passed. */
static uint8_t page_in_ram[PAGE_BYTES] __attribute__((aligned(4)));

/* core 1 runs, and pauses for flash work (sc_pico_flash_note_core1):
 * until then it waits in the boot ROM and nothing of it reads flash */
static volatile bool is_core1_running = false;

/* set by sc_pico_flash_open once the chip is known to be 4 MB or more */
static bool is_chip_big_enough = false;

/* A region of the chip (an sc_flash's ctx). */
typedef struct region {
  /* its first byte, as an offset into the chip */
  uint32_t chip_offset;
  uint32_t bytes;
} region;

static const region data_partition = {SC_PICO_DATA_PARTITION_OFFSET,
                                      SC_PICO_DATA_PARTITION_BYTES};
static const region store_partition = {SC_PICO_STORE_PARTITION_OFFSET,
                                       SC_PICO_STORE_PARTITION_BYTES};

/* What one flash_safe_execute call does (its callback gets one
 * pointer). */
typedef struct flash_job {
  /* offset into the chip */
  uint32_t chip_offset;
  /* bytes to erase or program */
  uint32_t length;
  /* the page to program (RAM), or NULL for an erase */
  const uint8_t* data;
} flash_job;

/* Runs inside flash_safe_execute: interrupts off. The SDK's erase and
 * program functions run from RAM, leave XIP for the operation and
 * bring it back (and flush its cache) before they return. */
static void run_job(void* param) {
  const flash_job* job = param;
  if(job->data == NULL) {
    flash_range_erase(job->chip_offset, job->length);
  } else {
    flash_range_program(job->chip_offset, job->data, job->length);
  }
}

/* Sends the 4 bytes at param (the command, then three zeros) and reads
 * the JEDEC id back into them (a byte during the command, then
 * manufacturer, type, capacity); interrupts off, as run_job. The
 * buffer is on the caller's stack: a constant could sit in flash, which
 * cannot be read while the command runs. */
static void read_jedec_id(void* param) {
  uint8_t* buffer = param;
  flash_do_cmd(buffer, buffer, 4);
}

/* the chip's bytes from its JEDEC id, or 0 when unreadable */
static uint32_t read_chip_bytes(void) {
  uint8_t answer[4] = {JEDEC_READ_ID, 0, 0, 0};
  if(sc_pico_flash_safely(read_jedec_id, answer) != PICO_OK) return 0;
  /* answer[3] is the capacity as a power of two */
  uint8_t capacity = answer[3];
  if(capacity == 0 || capacity > JEDEC_CAPACITY_MAX) return 0;
  return 1u << capacity;
}

/* true when offset..offset+length lies inside the region (no overflow:
 * each part is checked against the size on its own first) */
static bool is_inside(const region* place, uint32_t offset, uint32_t length) {
  if(is_chip_big_enough == false) return false;
  if(offset > place->bytes) return false;
  if(length > place->bytes) return false;
  return offset + length <= place->bytes;
}

static int32_t read_region(void* ctx, uint32_t offset, void* out,
                           uint32_t length) {
  const region* place = ctx;
  if(is_inside(place, offset, length) == false) return -1;
  /* The flash is mapped at XIP_BASE, so reading is a plain copy; the
   * SDK's erase and program flush the XIP cache, so this never sees
   * stale bytes. */
  const uint8_t* mapped =
    (const uint8_t*)(XIP_BASE + place->chip_offset + offset);
  memcpy(out, mapped, length);
  return 0;
}

static int32_t erase_region(void* ctx, uint32_t offset, uint32_t length) {
  const region* place = ctx;
  if(is_inside(place, offset, length) == false) return -1;
  if(offset % SECTOR_BYTES != 0 || length % SECTOR_BYTES != 0) return -1;
  /* one sector at a time: interrupts are off for ~50 ms each, not for
   * the whole range */
  for(uint32_t done = 0; done < length; done += SECTOR_BYTES) {
    flash_job job = {place->chip_offset + offset + done, SECTOR_BYTES, NULL};
    if(sc_pico_flash_safely(run_job, &job) != PICO_OK) return -1;
  }
  return 0;
}

static int32_t program_region(void* ctx, uint32_t offset, const void* data,
                              uint32_t length) {
  const region* place = ctx;
  if(is_inside(place, offset, length) == false) return -1;
  if(offset % PAGE_BYTES != 0 || length % PAGE_BYTES != 0) return -1;
  const uint8_t* source = data;
  for(uint32_t done = 0; done < length; done += PAGE_BYTES) {
    memcpy(page_in_ram, source + done, PAGE_BYTES);
    flash_job job = {place->chip_offset + offset + done, PAGE_BYTES,
                     page_in_ram};
    if(sc_pico_flash_safely(run_job, &job) != PICO_OK) return -1;
  }
  return 0;
}

void sc_pico_flash_note_core1(void) { is_core1_running = true; }

bool sc_pico_flash_is_core1_running(void) { return is_core1_running; }

int sc_pico_flash_safely(void (*function)(void*), void* param) {
  /* before core 1 runs, flash_safe_execute would refuse (no core to
   * pause): interrupts off is all it takes then */
  if(is_core1_running == false) {
    uint32_t saved = save_and_disable_interrupts();
    function(param);
    restore_interrupts(saved);
    return PICO_OK;
  }
  return flash_safe_execute(function, param, SAFE_ZONE_TIMEOUT_MS);
}

static int32_t open_region(sc_flash* flash, const region* place) {
  memset(flash, 0, sizeof *flash);
  flash->read = read_region;
  flash->erase = erase_region;
  flash->program = program_region;
  /* safe: the functions above only read the region */
  flash->ctx = (void*)place;
  flash->sector_bytes = SECTOR_BYTES;
  flash->page_bytes = PAGE_BYTES;
  /* A smaller chip mirrors high addresses onto low ones: 0x3C0000 on a
   * 2 MB part is 0x1C0000, inside the firmware. size 0 keeps every
   * call out. */
  is_chip_big_enough = read_chip_bytes() >= SC_PICO_FLASH_CHIP_BYTES;
  if(is_chip_big_enough == false) {
    flash->size = 0;
    return -1;
  }
  flash->size = place->bytes;
  return 0;
}

int32_t sc_pico_flash_open(sc_flash* flash) {
  return open_region(flash, &data_partition);
}

int32_t sc_pico_flash_open_store(sc_flash* flash) {
  return open_region(flash, &store_partition);
}

const uint8_t* sc_pico_flash_mapped(const sc_flash* flash, uint32_t offset) {
  const region* place = flash->ctx;
  return (const uint8_t*)(XIP_BASE + place->chip_offset + offset);
}
