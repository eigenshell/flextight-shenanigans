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
#define CORE1_PAUSE_TIMEOUT_MS 100
#define JEDEC_READ_IDENTIFICATION_COMMAND 0x9Fu
#define JEDEC_ANSWER_CAPACITY_LOG2_INDEX 3
#define JEDEC_CAPACITY_LOG2_MAX 31u

static uint8_t page_in_ram[PAGE_BYTES] __attribute__((aligned(4)));

static volatile bool is_core1_running = false;

static bool is_chip_big_enough = false;

typedef struct region {
  uint32_t chip_offset;
  uint32_t bytes;
} region;

static const region data_partition = {SC_PICO_DATA_PARTITION_OFFSET,
                                      SC_PICO_DATA_PARTITION_BYTES};
static const region store_partition = {SC_PICO_STORE_PARTITION_OFFSET,
                                       SC_PICO_STORE_PARTITION_BYTES};

typedef struct flash_job {
  uint32_t chip_offset;
  uint32_t length_bytes;
  const uint8_t* page_to_program_or_null_to_erase;
} flash_job;

static void run_job(void* param) {
  const flash_job* job = param;
  if(job->page_to_program_or_null_to_erase == NULL) {
    flash_range_erase(job->chip_offset, job->length_bytes);
  } else {
    flash_range_program(job->chip_offset, job->page_to_program_or_null_to_erase,
                        job->length_bytes);
  }
}

static void read_jedec_id(void* command_then_answer_bytes) {
  uint8_t* buffer = command_then_answer_bytes;
  flash_do_cmd(buffer, buffer, 4);
}

static uint32_t read_chip_bytes_or_zero(void) {
  uint8_t answer[4] = {JEDEC_READ_IDENTIFICATION_COMMAND, 0, 0, 0};
  if(sc_pico_flash_run_with_no_flash_reads(read_jedec_id, answer) != PICO_OK) {
    return 0;
  }
  uint8_t capacity_log2 = answer[JEDEC_ANSWER_CAPACITY_LOG2_INDEX];
  if(capacity_log2 == 0 || capacity_log2 > JEDEC_CAPACITY_LOG2_MAX) return 0;
  return 1u << capacity_log2;
}

static bool is_range_inside(const region* place, uint32_t offset,
                            uint32_t length) {
  if(is_chip_big_enough == false) return false;
  if(offset > place->bytes) return false;
  if(length > place->bytes) return false;
  return offset + length <= place->bytes;
}

static int32_t read_region(void* ctx, uint32_t offset, void* out,
                           uint32_t length) {
  const region* place = ctx;
  if(is_range_inside(place, offset, length) == false) return -1;
  const uint8_t* mapped =
    (const uint8_t*)(XIP_BASE + place->chip_offset + offset);
  memcpy(out, mapped, length);
  return 0;
}

static int32_t erase_region(void* ctx, uint32_t offset, uint32_t length) {
  const region* place = ctx;
  if(is_range_inside(place, offset, length) == false) return -1;
  if(offset % SECTOR_BYTES != 0 || length % SECTOR_BYTES != 0) return -1;
  for(uint32_t done = 0; done < length; done += SECTOR_BYTES) {
    flash_job job = {place->chip_offset + offset + done, SECTOR_BYTES, NULL};
    if(sc_pico_flash_run_with_no_flash_reads(run_job, &job) != PICO_OK) {
      return -1;
    }
  }
  return 0;
}

static int32_t program_region(void* ctx, uint32_t offset, const void* data,
                              uint32_t length) {
  const region* place = ctx;
  if(is_range_inside(place, offset, length) == false) return -1;
  if(offset % PAGE_BYTES != 0 || length % PAGE_BYTES != 0) return -1;
  const uint8_t* source = data;
  for(uint32_t done = 0; done < length; done += PAGE_BYTES) {
    memcpy(page_in_ram, source + done, PAGE_BYTES);
    flash_job job = {place->chip_offset + offset + done, PAGE_BYTES,
                     page_in_ram};
    if(sc_pico_flash_run_with_no_flash_reads(run_job, &job) != PICO_OK) {
      return -1;
    }
  }
  return 0;
}

void sc_pico_flash_note_core1_pausable(void) { is_core1_running = true; }

bool sc_pico_flash_is_core1_running(void) { return is_core1_running; }

static int run_with_interrupts_off_as_flash_safe_execute_has_no_core1_to_pause(
  void (*function)(void*), void* argument) {
  uint32_t saved = save_and_disable_interrupts();
  function(argument);
  restore_interrupts(saved);
  return PICO_OK;
}

int sc_pico_flash_run_with_no_flash_reads(void (*function)(void*),
                                          void* argument) {
  if(is_core1_running == false) {
    return run_with_interrupts_off_as_flash_safe_execute_has_no_core1_to_pause(
      function, argument);
  }
  return flash_safe_execute(function, argument, CORE1_PAUSE_TIMEOUT_MS);
}

static void* context_only_read_from(const region* place) {
  return (void*)place;
}

static int32_t open_region(sc_flash* flash, const region* place) {
  memset(flash, 0, sizeof *flash);
  flash->read = read_region;
  flash->erase = erase_region;
  flash->program = program_region;
  flash->ctx = context_only_read_from(place);
  flash->sector_bytes = SECTOR_BYTES;
  flash->page_bytes = PAGE_BYTES;
  is_chip_big_enough = read_chip_bytes_or_zero() >= SC_PICO_FLASH_CHIP_BYTES;
  if(is_chip_big_enough == false) {
    flash->sector_multiple_region_bytes = 0;
    return -1;
  }
  flash->sector_multiple_region_bytes = place->bytes;
  return 0;
}

int32_t sc_pico_flash_open_data_partition(sc_flash* flash) {
  return open_region(flash, &data_partition);
}

int32_t sc_pico_flash_open_store(sc_flash* flash) {
  return open_region(flash, &store_partition);
}

const uint8_t* sc_pico_flash_mapped_address(const sc_flash* flash,
                                            uint32_t offset) {
  const region* place = flash->ctx;
  return (const uint8_t*)(XIP_BASE + place->chip_offset + offset);
}
