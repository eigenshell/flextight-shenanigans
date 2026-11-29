/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "io_scsi_pico.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../ftio/io_scsi.h"
#include "sc_pico_scsi.h"

/* the IDs 0..6 a target can have: 7 is ours */
#define TARGET_IDS SC_PICO_SCSI_OWN_ID
/* the presence check: INQUIRY with sc_connect's allocation length */
#define PRESENCE_INQUIRY_LENGTH 96
#define PRESENCE_TIMEOUT_MS 3000
/* the SCSI status byte's code bits (SCSI-2 7.3: bits 1-5) and GOOD */
#define STATUS_CODE_MASK 0x3Eu
#define STATUS_GOOD 0x00u
/* REQUEST SENSE data: the sense key in byte 2 (low 4 bits), the
 * additional sense code and qualifier in bytes 12 and 13 */
#define SENSE_KEY_AT 2
#define SENSE_KEY_MASK 0x0Fu
#define SENSE_ASC_AT 12
#define SENSE_ASCQ_AT 13
/* io_sleep_ms calls the idle op between waits this long */
#define SLEEP_STEP_NS 100000u
#define US_PER_MS 1000u
/* no ID has answered selection yet */
#define NO_ID (-1)
/* io_error_text's longest text, NUL included */
#define ERROR_TEXT_MAX 160

/* The open scanner: its SCSI ID (IO_NO_SCANNER: none). */
io_scanner_handle g_io_scanner = IO_NO_SCANNER;

/* the bus ops io_scsi_pico_start was given (the clock, the idle op) */
static const sc_pico_scsi_bus_ops* bus = NULL;
/* per ID: its INQUIRY was good only without the parity check */
static bool is_parity_off[TARGET_IDS];
/* the ID that last answered selection, tried first; NO_ID: none yet */
static int32_t answered_id = NO_ID;
/* io_now_ms: microseconds counted since the first reading, and the
 * bus clock's last reading */
static uint64_t counted_us = 0;
static uint32_t last_reading_us = 0;
static bool is_clock_started = false;
/* the last command that failed, and its target, for io_error_text */
static sc_pico_scsi_result last_failure;
static uint8_t last_failed_id = 0;
static char error_text[ERROR_TEXT_MAX];

/* Candidate index's SCSI ID: the last answering ID first, then the
 * others in ascending order. */
static uint8_t get_candidate_id(uint32_t index) {
  if(answered_id == NO_ID) return (uint8_t)index;
  if(index == 0) return (uint8_t)answered_id;
  /* index 1.. walks the other IDs: skip over answered_id */
  uint32_t id = index - 1;
  if(id >= (uint32_t)answered_id) id++;
  return (uint8_t)id;
}

/* One command as the initiator takes it, autosense on. */
static sc_pico_scsi_result run(uint8_t target_id, const uint8_t* cdb,
                               uint8_t cdb_length, uint8_t direction,
                               uint8_t* data, uint32_t data_length,
                               uint32_t timeout_ms, bool check_parity) {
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

/* What ftio's callers get for result: the bytes moved, or an io_result
 * (the failure kept for io_error_text). */
static int32_t judge(uint8_t target_id, const sc_pico_scsi_result* result) {
  if(result->outcome == SC_PICO_SCSI_OK &&
     (result->status & STATUS_CODE_MASK) == STATUS_GOOD) {
    /* safe: at most a command's data_length, far below 2^31 */
    return (int32_t)result->transferred;
  }
  last_failure = *result;
  last_failed_id = target_id;
  switch(result->outcome) {
    case SC_PICO_SCSI_TIMEOUT:
      return IO_TIMED_OUT;
    case SC_PICO_SCSI_BAD_REQUEST:
      return IO_REJECTED;
    case SC_PICO_SCSI_OK:
    case SC_PICO_SCSI_NO_SELECT:
    case SC_PICO_SCSI_PARITY:
    case SC_PICO_SCSI_OVERRUN:
    case SC_PICO_SCSI_PHASE:
      break;
  }
  return IO_COMPLETED_WITH_ERROR;
}

/* INQUIRY to target_id, into answer (the presence check). */
static sc_pico_scsi_result inquire(uint8_t target_id,
                                   uint8_t answer[PRESENCE_INQUIRY_LENGTH],
                                   bool check_parity) {
  static const uint8_t inquiry[6] = {0x12, 0, 0, 0, PRESENCE_INQUIRY_LENGTH, 0};
  return run(target_id, inquiry, sizeof inquiry, IO_FROM_DEVICE, answer,
             PRESENCE_INQUIRY_LENGTH, PRESENCE_TIMEOUT_MS, check_parity);
}

void io_scsi_pico_start(const sc_pico_scsi_bus_ops* bus_ops) {
  bus = bus_ops;
  memset(is_parity_off, 0, sizeof is_parity_off);
  answered_id = NO_ID;
  counted_us = 0;
  is_clock_started = false;
  memset(&last_failure, 0, sizeof last_failure);
  g_io_scanner = IO_NO_SCANNER;
}

uint32_t io_candidate_count(void) { return TARGET_IDS; }

io_scanner_handle io_open_candidate(uint32_t index, io_text_function* say,
                                    void* context) {
  if(bus == NULL || index >= TARGET_IDS) return IO_NO_SCANNER;
  uint8_t id = get_candidate_id(index);
  uint8_t answer[PRESENCE_INQUIRY_LENGTH];
  sc_pico_scsi_result result = inquire(id, answer, is_parity_off[id] == false);
  /* a target that sends no (or wrong) parity: its INQUIRY once more
   * without the check; good then, the check stays off for it */
  if(result.outcome == SC_PICO_SCSI_PARITY && is_parity_off[id] == false) {
    sc_pico_scsi_result unchecked = inquire(id, answer, false);
    if(unchecked.outcome == SC_PICO_SCSI_OK) {
      is_parity_off[id] = true;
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
    /* 250 ms of selection timeout: USB and Wi-Fi get a turn before the
     * next ID */
    if(bus->idle != NULL) bus->idle(bus->context);
    return IO_NO_SCANNER;
  }
  answered_id = id;
  return id;
}

void io_close_scanner(io_scanner_handle device) {
  /* a handle is only an ID: nothing to free */
  (void)device;
}

int32_t io_send_command(const uint8_t* cdb, int32_t cdb_length, uint8_t dir,
                        uint8_t* data, uint32_t data_length,
                        uint32_t timeout_ms) {
  return io_send_command_to(g_io_scanner, cdb, cdb_length, dir, data,
                            data_length, timeout_ms);
}

int32_t io_send_command_to(io_scanner_handle device, const uint8_t* cdb,
                           int32_t cdb_length, uint8_t dir, uint8_t* data,
                           uint32_t data_length, uint32_t timeout_ms) {
  if(bus == NULL ||
     device < 0 ||
     device >= TARGET_IDS ||
     cdb_length < 1 ||
     cdb_length > SC_PICO_SCSI_CDB_MAX) {
    memset(&last_failure, 0, sizeof last_failure);
    last_failure.outcome = SC_PICO_SCSI_BAD_REQUEST;
    last_failure.status = SC_PICO_SCSI_NO_BYTE;
    last_failed_id = 0;
    return IO_REJECTED;
  }
  /* safe: both checked just above (0..6 and 1..16) */
  uint8_t id = (uint8_t)device;
  sc_pico_scsi_result result =
    run(id, cdb, (uint8_t)cdb_length, dir, data, data_length, timeout_ms,
        is_parity_off[id] == false);
  return judge(id, &result);
}

const char* io_error_text(int32_t code) {
  const sc_pico_scsi_result* failure = &last_failure;
  unsigned id = last_failed_id;
  switch(code) {
    case IO_SHORT_REPLY:
      snprintf(error_text, sizeof error_text, "short reply (underrun)");
      return error_text;
    case IO_REJECTED:
    case IO_TIMED_OUT:
    case IO_COMPLETED_WITH_ERROR:
      break;
    default:
      snprintf(error_text, sizeof error_text, "code %d", (int)code);
      return error_text;
  }
  switch(failure->outcome) {
    case SC_PICO_SCSI_OK:
      if(failure->sense_length > SENSE_ASCQ_AT) {
        snprintf(error_text, sizeof error_text,
                 "ID %u: I/O completed with error status=%02x sense key=%x "
                 "asc=%02x ascq=%02x",
                 id, failure->status,
                 failure->sense[SENSE_KEY_AT] & SENSE_KEY_MASK,
                 failure->sense[SENSE_ASC_AT], failure->sense[SENSE_ASCQ_AT]);
      } else {
        snprintf(error_text, sizeof error_text,
                 "ID %u: I/O completed with error status=%02x", id,
                 failure->status);
      }
      break;
    case SC_PICO_SCSI_NO_SELECT:
      snprintf(error_text, sizeof error_text,
               "ID %u: no target answered selection", id);
      break;
    case SC_PICO_SCSI_TIMEOUT:
      snprintf(error_text, sizeof error_text,
               "ID %u: timed out (the bus is %s)", id,
               sc_pico_scsi_is_bus_idle() ? "free again" : "still busy");
      break;
    case SC_PICO_SCSI_PARITY:
      snprintf(error_text, sizeof error_text,
               "ID %u: parity error from the target (status=%02x)", id,
               failure->status);
      break;
    case SC_PICO_SCSI_OVERRUN:
      snprintf(error_text, sizeof error_text,
               "ID %u: the target moved more data than asked (status=%02x)", id,
               failure->status);
      break;
    case SC_PICO_SCSI_PHASE:
      snprintf(error_text, sizeof error_text,
               "ID %u: bus protocol error (status=%02x message=%02x)", id,
               failure->status, failure->last_message);
      break;
    case SC_PICO_SCSI_BAD_REQUEST:
      snprintf(error_text, sizeof error_text,
               "ID %u: the command was malformed", id);
      break;
  }
  return error_text;
}

uint32_t io_now_ms(void) {
  if(bus == NULL) return 0;
  uint32_t reading_us = bus->now_us(bus->context);
  /* unsigned subtraction: right across the bus clock's 32-bit wrap
   * (every 71 minutes), as long as io_now_ms runs at least that often;
   * a longer gap loses whole wraps, which no wait above can span */
  if(is_clock_started) counted_us += (uint32_t)(reading_us - last_reading_us);
  is_clock_started = true;
  last_reading_us = reading_us;
  /* the cast keeps the low 32 bits: a millisecond clock that wraps at
   * 2^32, as io_scsi.h promises */
  return (uint32_t)(counted_us / US_PER_MS);
}

void io_sleep_ms(uint32_t ms) {
  if(bus == NULL) return;
  uint32_t start_ms = io_now_ms();
  while(io_now_ms() - start_ms < ms) {
    if(bus->idle != NULL) bus->idle(bus->context);
    bus->delay_ns(bus->context, SLEEP_STEP_NS);
  }
}

/* ---- the flood's read queue (sc_stream.c's sc_read_flood) ----------- */

/* One command at a time (the initiator has no queue): an issue only
 * notes the request, the wait runs its READ into the one buffer every
 * slot shares and hands back how it ended. The flood reaps in order and
 * is done with a line before its next wait, so one block's room is all
 * it takes (eight would be 381 KB at bin 1). Not overlapped: the
 * scanner idles while a block is handed on (Part G measures and tunes
 * the data-in throughput). The buffer is the heap's while it is open. */
struct io_read_queue {
  uint8_t cdb[10];
  uint16_t block_length;
  uint32_t timeout_ms;
  io_text_function* say;
  void* context;
  uint8_t* buffer;
};

io_read_queue* io_read_queue_open(int32_t depth, const uint8_t cdb[10],
                                  uint16_t block_length, uint32_t timeout_ms,
                                  io_text_function* say, void* context) {
  if(depth < 1 || block_length == 0) return NULL;
  io_read_queue* queue = calloc(1, sizeof *queue);
  if(queue == NULL) return NULL;
  queue->buffer = malloc(block_length);
  if(queue->buffer == NULL) {
    if(say != NULL) say(context, "\nflood: no memory for its buffer\n");
    free(queue);
    return NULL;
  }
  memcpy(queue->cdb, cdb, sizeof queue->cdb);
  queue->block_length = block_length;
  queue->timeout_ms = timeout_ms;
  queue->say = say;
  queue->context = context;
  return queue;
}

uint8_t* io_read_queue_buffer(io_read_queue* queue, int32_t slot) {
  (void)slot;
  return queue->buffer;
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
  int32_t answer =
    io_send_command(queue->cdb, sizeof queue->cdb, IO_FROM_DEVICE,
                    queue->buffer, queue->block_length, queue->timeout_ms);
  *got = 0;
  if(answer >= 0) {
    /* safe: answer >= 0, at most block_length */
    *got = (uint32_t)answer;
    return *got == queue->block_length ? IO_READ_FULL : IO_READ_SHORT;
  }
  if(queue->say != NULL) {
    char line[160];
    snprintf(line, sizeof line, "\nflood read %ld: %s\n", seq,
             io_error_text(answer));
    queue->say(queue->context, line);
  }
  return answer == IO_TIMED_OUT ? IO_READ_TIMEOUT : IO_READ_ERROR;
}

void io_read_queue_close(io_read_queue* queue, int32_t cancel) {
  (void)cancel;
  if(queue == NULL) return;
  free(queue->buffer);
  free(queue);
}
