/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "io_scsi_pico.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_scsi.h"
#include "sc_pico_bus_diary.h"
#include "sc_pico_scsi.h"

#define TARGET_ID_COUNT SC_PICO_SCSI_OWN_ID
#define PRESENCE_INQUIRY_LENGTH 96
#define PRESENCE_TIMEOUT_MS 3000
#define STATUS_CODE_MASK 0x3Eu
#define STATUS_GOOD 0x00u
#define SENSE_KEY_AT 2
#define SENSE_KEY_MASK 0x0Fu
#define SENSE_ASC_AT 12
#define SENSE_ASCQ_AT 13
#define IDLE_STEP_IN_SLEEP_NS 100000u
#define US_PER_MS 1000u
#define NO_ANSWERED_ID (-1)
#define ERROR_TEXT_CAPACITY 160

static const sc_pico_scsi_bus_ops* bus = NULL;
static bool is_parity_check_off[TARGET_ID_COUNT];
static int32_t last_answered_id = NO_ANSWERED_ID;
static uint64_t counted_us_since_first_reading = 0;
static uint32_t last_reading_us = 0;
static bool is_clock_started = false;
static sc_pico_scsi_result last_failure;
static uint8_t last_failed_id = 0;
static char error_text[ERROR_TEXT_CAPACITY];
static sc_pico_diary live_diary;
static sc_pico_diary wedge_snapshot;
static uint32_t wedge_snapshot_sequence_odd_while_copied = 0;
static uint32_t wedge_snapshot_sequence_taken = 0;

static uint8_t get_candidate_id(uint32_t index) {
  if(last_answered_id == NO_ANSWERED_ID) return (uint8_t)index;
  if(index == 0) return (uint8_t)last_answered_id;
  uint32_t id = index - 1;
  if(id >= (uint32_t)last_answered_id) id++;
  return (uint8_t)id;
}

static sc_pico_scsi_result run_with_autosense(
  uint8_t target_id, const uint8_t* cdb, uint8_t cdb_length, uint8_t direction,
  uint8_t* data, uint32_t data_length, uint32_t timeout_ms, bool check_parity) {
  sc_pico_scsi_command command;
  memset(&command, 0, sizeof command);
  command.target_id = target_id;
  command.cdb_length = cdb_length;
  memcpy(command.cdb, cdb, cdb_length);
  command.direction = SC_PICO_SCSI_DATA_NONE;
  if(data_length > 0 && direction == IO_FROM_DEVICE) {
    command.direction = SC_PICO_SCSI_DATA_IN;
    command.data_in = data;
  }
  if(data_length > 0 && direction == IO_TO_DEVICE) {
    command.direction = SC_PICO_SCSI_DATA_OUT;
    command.data_out = data;
  }
  command.data_length = data_length;
  command.check_parity = check_parity;
  command.autosense = true;
  command.timeout_ms = timeout_ms;
  if(timeout_ms > SC_PICO_SCSI_MAX_TIMEOUT_MS)
    command.timeout_ms = SC_PICO_SCSI_MAX_TIMEOUT_MS;
  return sc_pico_scsi_run(&command);
}

static int32_t get_bytes_moved_or_io_result(uint8_t target_id,
                                            const sc_pico_scsi_result* result) {
  if(result->outcome == SC_PICO_SCSI_OK &&
     (result->status & STATUS_CODE_MASK) == STATUS_GOOD &&
     result->transferred_bytes <= INT32_MAX) {
    return (int32_t)result->transferred_bytes;
  }
  last_failure = *result;
  last_failed_id = target_id;
  switch(result->outcome) {
    case SC_PICO_SCSI_TIMEOUT:
      return IO_TIMED_OUT;
    case SC_PICO_SCSI_BAD_REQUEST:
      return IO_REJECTED_BY_OS;
    case SC_PICO_SCSI_OK:
    case SC_PICO_SCSI_NO_SELECT:
    case SC_PICO_SCSI_PARITY:
    case SC_PICO_SCSI_OVERRUN:
    case SC_PICO_SCSI_PHASE:
      break;
  }
  return IO_COMPLETED_WITH_ERROR_STATUS;
}

static sc_pico_scsi_result send_presence_inquiry(
  uint8_t target_id, uint8_t answer[PRESENCE_INQUIRY_LENGTH],
  bool check_parity) {
  static const uint8_t inquiry[6] = {0x12, 0, 0, 0, PRESENCE_INQUIRY_LENGTH, 0};
  return run_with_autosense(target_id, inquiry, sizeof inquiry, IO_FROM_DEVICE,
                            answer, PRESENCE_INQUIRY_LENGTH,
                            PRESENCE_TIMEOUT_MS, check_parity);
}

void io_scsi_pico_start(const sc_pico_scsi_bus_ops* clock_and_idle_bus_ops) {
  bus = clock_and_idle_bus_ops;
  memset(is_parity_check_off, 0, sizeof is_parity_check_off);
  last_answered_id = NO_ANSWERED_ID;
  counted_us_since_first_reading = 0;
  is_clock_started = false;
  memset(&last_failure, 0, sizeof last_failure);
}

uint32_t io_candidate_count(void) { return TARGET_ID_COUNT; }

io_scanner_handle io_open_candidate(uint32_t index,
                                    io_failure_lines_function* say,
                                    void* context) {
  if(bus == NULL || index >= TARGET_ID_COUNT) return IO_NO_SCANNER;
  uint8_t id = get_candidate_id(index);
  uint8_t answer[PRESENCE_INQUIRY_LENGTH];
  sc_pico_scsi_result result =
    send_presence_inquiry(id, answer, is_parity_check_off[id] == false);
  if(result.outcome == SC_PICO_SCSI_PARITY &&
     is_parity_check_off[id] == false) {
    sc_pico_scsi_result unchecked = send_presence_inquiry(id, answer, false);
    if(unchecked.outcome == SC_PICO_SCSI_OK) {
      is_parity_check_off[id] = true;
      if(say != NULL) {
        char line[96];
        snprintf(line, sizeof line,
                 "SCSI ID %u answers with bad parity: parity checks off for "
                 "it\n",
                 (unsigned)id);
        say(context, line);
      }
    }
    result = unchecked;
  }
  if(result.outcome == SC_PICO_SCSI_NO_SELECT) {
    if(bus->idle_that_never_touches_the_bus != NULL)
      bus->idle_that_never_touches_the_bus(bus->context);
    return IO_NO_SCANNER;
  }
  last_answered_id = id;
  return id;
}

void io_close_scanner(io_scanner_handle device) { (void)device; }

static void note_in_the_diary(const uint8_t* cdb, int32_t cdb_length,
                              uint32_t asked_bytes,
                              const sc_pico_scsi_result* result) {
  sc_pico_diary_entry entry;
  memset(&entry, 0, sizeof entry);
  entry.at_ms = io_monotonic_ms();
  uint32_t kept_cdb_bytes = (uint32_t)cdb_length < sizeof entry.cdb
                              ? (uint32_t)cdb_length
                              : sizeof entry.cdb;
  memcpy(entry.cdb, cdb, kept_cdb_bytes);
  entry.outcome = (uint8_t)result->outcome;
  entry.status = result->status;
  entry.asked_bytes = asked_bytes;
  entry.moved_bytes = result->transferred_bytes;
  entry.elapsed_us = result->elapsed_us;
  entry.asserted_lines_at_the_end = result->asserted_lines_at_the_end;
  entry.drain = result->drain_before_selection;
  bool is_bus_still_busy = sc_pico_scsi_is_bus_idle() == false;
  if(sc_pico_diary_note_is_worth_keeping(&live_diary, &entry,
                                         is_bus_still_busy) == false)
    return;
  __atomic_add_fetch(&wedge_snapshot_sequence_odd_while_copied, 1,
                     __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);
  wedge_snapshot = live_diary;
  __atomic_add_fetch(&wedge_snapshot_sequence_odd_while_copied, 1,
                     __ATOMIC_RELEASE);
}

bool io_scsi_pico_take_a_new_wedge_text(char* out, size_t capacity) {
  uint32_t* sequence = &wedge_snapshot_sequence_odd_while_copied;
  uint32_t before = __atomic_load_n(sequence, __ATOMIC_ACQUIRE);
  if(before == wedge_snapshot_sequence_taken || before % 2 != 0) return false;
  sc_pico_diary_write_wedge_text(&wedge_snapshot, out, capacity);
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  if(__atomic_load_n(sequence, __ATOMIC_RELAXED) != before) return false;
  wedge_snapshot_sequence_taken = before;
  return true;
}

size_t io_scsi_pico_write_command_counts(char* out, size_t capacity) {
  return sc_pico_diary_write_counts(&live_diary, out, capacity);
}

int32_t io_send_command(io_scanner_handle device, const uint8_t* cdb,
                        int32_t cdb_length, uint8_t dir, uint8_t* data,
                        uint32_t data_length, uint32_t timeout_ms) {
  if(bus == NULL ||
     device < 0 ||
     device >= TARGET_ID_COUNT ||
     cdb_length < 1 ||
     cdb_length > SC_PICO_SCSI_CDB_MAX_BYTES) {
    memset(&last_failure, 0, sizeof last_failure);
    last_failure.outcome = SC_PICO_SCSI_BAD_REQUEST;
    last_failure.status = SC_PICO_SCSI_NO_BYTE;
    last_failed_id = 0;
    return IO_REJECTED_BY_OS;
  }
  uint8_t id = (uint8_t)device;
  sc_pico_scsi_result result =
    run_with_autosense(id, cdb, (uint8_t)cdb_length, dir, data, data_length,
                       timeout_ms, is_parity_check_off[id] == false);
  note_in_the_diary(cdb, cdb_length, data_length, &result);
  return get_bytes_moved_or_io_result(id, &result);
}

const char* io_describe_last_failure(int32_t code) {
  const sc_pico_scsi_result* failure = &last_failure;
  unsigned id = last_failed_id;
  switch(code) {
    case IO_SHORT_REPLY_FOUND_BY_CALLER:
      snprintf(error_text, sizeof error_text, "short reply (underrun)");
      return error_text;
    case IO_REJECTED_BY_OS:
    case IO_TIMED_OUT:
    case IO_COMPLETED_WITH_ERROR_STATUS:
      break;
    default:
      snprintf(error_text, sizeof error_text, "code %d", (int)code);
      return error_text;
  }
  size_t at = (size_t)snprintf(error_text, sizeof error_text, "ID %u: ", id);
  char* rest = error_text + at;
  size_t room = sizeof error_text - at;
  unsigned status = failure->status;
  switch(failure->outcome) {
    case SC_PICO_SCSI_OK:
      at = (size_t)snprintf(rest, room, "I/O completed with error status=%02x",
                            status);
      if(failure->sense_length > SENSE_ASCQ_AT)
        snprintf(rest + at, room - at, " sense key=%x asc=%02x ascq=%02x",
                 failure->sense[SENSE_KEY_AT] & SENSE_KEY_MASK,
                 failure->sense[SENSE_ASC_AT], failure->sense[SENSE_ASCQ_AT]);
      break;
    case SC_PICO_SCSI_NO_SELECT:
      snprintf(rest, room, "no target answered selection");
      break;
    case SC_PICO_SCSI_TIMEOUT:
      if(failure->drain_before_selection.check ==
         SC_PICO_SCSI_BUS_WAITS_FOR_DATA_FROM_US)
        snprintf(rest, room,
                 "the scanner is stuck waiting for data: "
                 "power-cycle it");
      else
        snprintf(rest, room, "timed out (the bus is %s)",
                 sc_pico_scsi_is_bus_idle() ? "free again" : "still busy");
      break;
    case SC_PICO_SCSI_PARITY:
      snprintf(rest, room, "parity error from the target (status=%02x)",
               status);
      break;
    case SC_PICO_SCSI_OVERRUN:
      snprintf(rest, room,
               "the target moved more data than asked (status=%02x)", status);
      break;
    case SC_PICO_SCSI_PHASE:
      snprintf(rest, room, "bus protocol error (status=%02x message=%02x)",
               status, failure->last_message);
      break;
    case SC_PICO_SCSI_BAD_REQUEST:
      snprintf(rest, room, "the command was malformed");
      break;
  }
  return error_text;
}

uint32_t io_monotonic_ms(void) {
  if(bus == NULL) return 0;
  uint32_t reading_us = bus->now_us(bus->context);
  uint32_t us_since_last_reading_within_one_wrap = reading_us - last_reading_us;
  if(is_clock_started)
    counted_us_since_first_reading += us_since_last_reading_within_one_wrap;
  is_clock_started = true;
  last_reading_us = reading_us;
  return (uint32_t)(counted_us_since_first_reading / US_PER_MS);
}

void io_sleep_ms(uint32_t ms) {
  if(bus == NULL) return;
  uint32_t start_ms = io_monotonic_ms();
  while(io_monotonic_ms() - start_ms < ms) {
    if(bus->idle_that_never_touches_the_bus != NULL)
      bus->idle_that_never_touches_the_bus(bus->context);
    bus->delay_ns(bus->context, IDLE_STEP_IN_SLEEP_NS);
  }
}

struct io_read_queue {
  io_scanner_handle scanner;
  uint8_t cdb[10];
  uint16_t block_length;
  uint32_t timeout_ms;
  io_failure_lines_function* say;
  void* context;
  uint8_t* one_block_every_slot_shares;
  sc_pico_pace pace;
};

io_read_queue* io_read_queue_open(io_scanner_handle scanner, int32_t depth,
                                  const uint8_t cdb[10], uint16_t block_length,
                                  uint32_t timeout_ms,
                                  io_failure_lines_function* say,
                                  void* context) {
  if(depth < 1 || block_length == 0) return NULL;
  io_read_queue* queue = calloc(1, sizeof *queue);
  if(queue == NULL) return NULL;
  queue->one_block_every_slot_shares = malloc(block_length);
  if(queue->one_block_every_slot_shares == NULL) {
    if(say != NULL) say(context, "\nflood: no memory for its buffer\n");
    free(queue);
    return NULL;
  }
  queue->scanner = scanner;
  memcpy(queue->cdb, cdb, sizeof queue->cdb);
  queue->block_length = block_length;
  queue->timeout_ms = timeout_ms;
  queue->say = say;
  queue->context = context;
  return queue;
}

uint8_t* io_read_queue_buffer(io_read_queue* queue, int32_t slot) {
  (void)slot;
  return queue->one_block_every_slot_shares;
}

int32_t io_read_queue_issue(io_read_queue* queue, int32_t slot, long seq) {
  (void)queue;
  (void)slot;
  (void)seq;
  return 0;
}

io_read_result io_read_queue_wait(io_read_queue* queue, int32_t slot, long seq,
                                  uint32_t timeout_ms, uint32_t* got) {
  (void)slot;
  (void)timeout_ms;
  uint32_t wait_ms = sc_pico_pace_wait_ms_before_the_next_read(&queue->pace);
  if(wait_ms > 0) io_sleep_ms(wait_ms);
  int32_t answer = io_send_command(
    queue->scanner, queue->cdb, sizeof queue->cdb, IO_FROM_DEVICE,
    queue->one_block_every_slot_shares, queue->block_length, queue->timeout_ms);
  *got = 0;
  if(answer >= 0) {
    *got = (uint32_t)answer;
    bool is_full = *got == queue->block_length;
    sc_pico_pace_note_reply(&queue->pace, is_full, io_monotonic_ms());
    return is_full ? IO_READ_FULL : IO_READ_UNDERRUN;
  }
  if(queue->say != NULL) {
    char line[160];
    snprintf(line, sizeof line, "\nflood read %ld: %s\n", seq,
             io_describe_last_failure(answer));
    queue->say(queue->context, line);
  }
  return answer == IO_TIMED_OUT ? IO_READ_TIMEOUT : IO_READ_ERROR;
}

void io_read_queue_close(io_read_queue* queue, int32_t cancel) {
  (void)cancel;
  if(queue == NULL) return;
  free(queue->one_block_every_slot_shares);
  free(queue);
}
