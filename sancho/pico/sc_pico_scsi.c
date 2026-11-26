/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_scsi.c: one SCSI-2 command from selection to bus free, as the
 * bus's only initiator. Written from the SCSI-2 standard (ANSI
 * X3.131-1994): selection without arbitration, the information transfer
 * phases named by MSG, C/D and I/O, the asynchronous REQ/ACK handshake,
 * odd parity, the message system. The bus is reached only through
 * sc_pico_scsi_bus_ops (see sc_pico_scsi.h). */
#include "sc_pico_scsi.h"

#include <stddef.h>
#include <string.h>

/* On the RP2350 the byte loop runs from RAM: a flash (XIP) cache miss
 * costs microseconds per byte. IN_RAM puts a function there; a function
 * inlined into another lands wherever that one is, so the loop itself
 * (run_phases) is LOOP_IN_RAM: in RAM and never inlined into run_command,
 * which stays in flash. The SDK's device build defines PICO_ON_DEVICE; on
 * the host the functions stay as they are. */
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE == 1
#include "pico/platform/sections.h"
#define IN_RAM(function_name) __not_in_flash_func(function_name)
#define LOOP_IN_RAM(function_name) __no_inline_not_in_flash_func(function_name)
#else
#define IN_RAM(function_name) function_name
#define LOOP_IN_RAM(function_name) function_name
#endif

/* ---- SCSI-2 bus timing ------------------------------------------------ */

/* how long lines must stay put before a change counts */
#define BUS_SETTLE_DELAY_NS 400u
/* after bus free, before selection starts */
#define BUS_CLEAR_DELAY_NS 800u
/* the most two lines may differ in arrival at the far end */
#define DESKEW_DELAY_NS 45u
/* the cable's own skew */
#define CABLE_SKEW_DELAY_NS 10u
/* a target answers selection within this (the standard's recommended
 * selection time-out delay) */
#define SELECTION_TIMEOUT_US 250000u
/* a target checks a selection is still valid within this after
 * asserting BSY */
#define SELECTION_ABORT_TIME_US 200u

/* ---- our own limits --------------------------------------------------- */

/* after a timeout, dummy bytes are clocked for at most this long */
#define RECOVERY_LIMIT_US 10000000u
/* bus_ops->idle is called about this often while we wait */
#define IDLE_INTERVAL_US 1000u
/* bus reads between two clock readings while polling: reading the clock
 * costs more than reading the bus */
#define READS_PER_CLOCK_CHECK 16u
/* the autosense's REQUEST SENSE gets this long */
#define SENSE_TIMEOUT_MS 3000u
/* an extended message's length byte of 0 means this many bytes follow */
#define EXTENDED_MESSAGE_LENGTH_OF_ZERO 256u

/* ---- SCSI codes ------------------------------------------------------- */

/* REQUEST SENSE: a 6-byte CDB with the allocation length in byte 4 */
#define REQUEST_SENSE 0x03
#define REQUEST_SENSE_CDB_LENGTH 6
#define REQUEST_SENSE_ALLOCATION_BYTE 4

/* The status byte holds its code in bits 1-5; bits 0, 6 and 7 are
 * reserved, so they are masked off before comparing. */
#define STATUS_CODE_MASK 0x3e
#define STATUS_GOOD 0x00
#define STATUS_CHECK_CONDITION 0x02

#define MESSAGE_COMMAND_COMPLETE 0x00
#define MESSAGE_EXTENDED 0x01
#define MESSAGE_SAVE_DATA_POINTER 0x02
#define MESSAGE_RESTORE_POINTERS 0x03
#define MESSAGE_NO_OPERATION 0x08
/* 0x20-0x2f are two-byte messages: one more byte follows */
#define MESSAGE_TWO_BYTE_FIRST 0x20
#define MESSAGE_TWO_BYTE_LAST 0x2f

/* The target names the phase with MSG, C/D and I/O while it asserts REQ.
 * Read as a 3-bit number (MSG = 4, C/D = 2, I/O = 1), they give these. */
typedef enum {
  PHASE_DATA_OUT = 0,
  PHASE_DATA_IN = 1,
  PHASE_COMMAND = 2,
  PHASE_STATUS = 3,
  /* MSG without C/D: reserved by the standard */
  PHASE_RESERVED_OUT = 4,
  PHASE_RESERVED_IN = 5,
  PHASE_MESSAGE_OUT = 6,
  PHASE_MESSAGE_IN = 7
} bus_phase;

/* What a MESSAGE IN byte asks of us. */
typedef enum {
  /* the command is done; bus free follows */
  MESSAGE_KIND_COMMAND_COMPLETE,
  /* the start of an extended message: a length byte and that many bytes
   * follow */
  MESSAGE_KIND_EXTENDED,
  /* the first byte of a two-byte message */
  MESSAGE_KIND_TWO_BYTE,
  /* remember where the data phase is */
  MESSAGE_KIND_SAVE_DATA_POINTER,
  /* go back to where SAVE DATA POINTER was (or the start) */
  MESSAGE_KIND_RESTORE_POINTERS,
  /* nothing for us to do: NO OPERATION, MESSAGE REJECT, DISCONNECT (the
   * bus free that follows comes without COMMAND COMPLETE), IDENTIFY, ...
   * Without ATN we cannot reject a message, so it is just taken. */
  MESSAGE_KIND_IGNORED
} message_kind;

/* How a wait for the target ended. */
typedef enum {
  /* REQ is asserted: the target offers or wants one byte */
  WAIT_REQUEST,
  /* the target released BSY: bus free */
  WAIT_BUS_FREE,
  /* the deadline passed first */
  WAIT_EXPIRED
} wait_outcome;

/* Everything one command needs between selection and bus free. */
typedef struct command_progress {
  /* the command being run */
  const sc_pico_scsi_command* command;
  /* what is handed back */
  sc_pico_scsi_result result;
  /* the deadline is deadline_length_us after deadline_start_us */
  uint32_t deadline_start_us;
  uint32_t deadline_length_us;
  /* when bus_ops->idle was last called */
  uint32_t last_idle_us;
  /* the next CDB byte to send */
  uint32_t cdb_index;
  /* the next data byte to move: at the end, the bytes transferred */
  uint32_t data_index;
  /* data_index at the last SAVE DATA POINTER */
  uint32_t saved_data_index;
  /* bytes still to come of an extended or two-byte message */
  uint32_t message_bytes_left;
  /* the next MESSAGE IN byte is an extended message's length */
  bool is_extended_length_next;
  /* a STATUS byte came */
  bool has_status;
  /* COMMAND COMPLETE came */
  bool has_command_complete;
  /* a byte checked for parity failed */
  bool has_parity_error;
  /* the target wanted data beyond the buffer or in the other direction */
  bool has_overrun;
  /* the target broke the protocol (see SC_PICO_SCSI_PHASE) */
  bool has_protocol_error;
  /* the deadline passed: the bus was released and every byte since is a
   * dummy, until the target lets go of BSY or the recovery gives up */
  bool is_recovering;
} command_progress;

/* the bus, from sc_pico_scsi_init; NULL until then */
static const sc_pico_scsi_bus_ops* bus_ops = NULL;

/* ---- the bus ops, by name --------------------------------------------- */

static inline uint32_t read_lines(void) {
  return bus_ops->read_lines(bus_ops->context);
}

static inline void drive_data(uint32_t data_lines) {
  bus_ops->drive_data(bus_ops->context, data_lines);
}

static inline void release_data(void) {
  bus_ops->release_data(bus_ops->context);
}

static inline void drive_control(uint32_t control_lines) {
  bus_ops->drive_control(bus_ops->context, control_lines);
}

static inline uint32_t now_us(void) {
  return bus_ops->now_us(bus_ops->context);
}

static inline void delay_ns(uint32_t delay) {
  bus_ops->delay_ns(bus_ops->context, delay);
}

/* ---- parity ----------------------------------------------------------- */

/* Is the number of 1 bits in bits odd? Fold the value onto itself: after
 * each XOR the lower half holds the XOR of both halves, so in the end bit
 * 0 is the XOR of every bit, which is 1 exactly when the count is odd. */
static inline bool has_odd_ones(uint32_t bits) {
  bits ^= bits >> 16;
  bits ^= bits >> 8;
  bits ^= bits >> 4;
  bits ^= bits >> 2;
  bits ^= bits >> 1;
  return (bits & 1u) == 1u;
}

/* The data lines for byte with odd parity: DBP is asserted when the byte
 * has an even number of 1 bits, so the nine lines always carry an odd
 * number. */
static inline uint32_t add_parity(uint8_t byte) {
  if(has_odd_ones(byte)) return byte;
  return byte | SC_PICO_SCSI_LINE_PARITY;
}

static inline bool is_parity_good(uint32_t lines) {
  return has_odd_ones(lines &
                      (SC_PICO_SCSI_LINE_DATA | SC_PICO_SCSI_LINE_PARITY));
}

/* Which phase do MSG, C/D and I/O name? */
static inline bus_phase get_phase(uint32_t lines) {
  uint32_t number = 0;
  if((lines & SC_PICO_SCSI_LINE_MSG) != 0) number += 4;
  if((lines & SC_PICO_SCSI_LINE_CD) != 0) number += 2;
  if((lines & SC_PICO_SCSI_LINE_IO) != 0) number += 1;
  /* safe: 0-7, and bus_phase numbers all eight */
  return (bus_phase)number;
}

/* ---- deadlines and waits ---------------------------------------------- */

static void start_deadline(command_progress* progress, uint32_t length_us) {
  progress->deadline_start_us = now_us();
  progress->deadline_length_us = length_us;
  progress->last_idle_us = progress->deadline_start_us;
}

/* Has the deadline passed? Also calls bus_ops->idle when it is due, as
 * every wait comes through here. The unsigned subtractions give the time
 * since a reading even when the clock wrapped in between. */
static bool IN_RAM(has_deadline_passed)(command_progress* progress) {
  uint32_t now = now_us();
  if(bus_ops->idle != NULL &&
     now - progress->last_idle_us >= IDLE_INTERVAL_US) {
    progress->last_idle_us = now;
    bus_ops->idle(bus_ops->context);
  }
  return now - progress->deadline_start_us >= progress->deadline_length_us;
}

/* Is the bus free: BSY and SEL released, and still so a bus settle delay
 * later? */
static bool IN_RAM(is_bus_free)(void) {
  const uint32_t busy_lines = SC_PICO_SCSI_LINE_BSY | SC_PICO_SCSI_LINE_SEL;
  if((read_lines() & busy_lines) != 0) return false;
  delay_ns(BUS_SETTLE_DELAY_NS);
  return (read_lines() & busy_lines) == 0;
}

/* Waits for bus free (then a bus clear delay) or the deadline. Returns
 * true when the bus is free. */
static bool wait_for_bus_free(command_progress* progress) {
  for(;;) {
    if(is_bus_free()) {
      delay_ns(BUS_CLEAR_DELAY_NS);
      return true;
    }
    if(has_deadline_passed(progress)) return false;
  }
}

/* Reads the bus once, and when REQ is asserted, once more, and returns
 * that second snapshot: the data and phase lines were set before REQ,
 * and a REQ that reads asserted twice is no glitch (SCSI's REQ and ACK
 * are known to ring). REQ in the result is asserted only when both reads
 * saw it. */
static inline uint32_t read_request(void) {
  uint32_t seen = read_lines();
  if((seen & SC_PICO_SCSI_LINE_REQ) == 0) return seen;
  return read_lines();
}

/* Waits until the target asserts REQ, releases BSY, or the deadline
 * passes. On WAIT_REQUEST, *lines is the snapshot from read_request: it
 * holds the phase and, in an in-phase, the target's byte. */
static wait_outcome IN_RAM(wait_for_request)(command_progress* progress,
                                             uint32_t* lines) {
  for(;;) {
    for(uint32_t read = 0; read < READS_PER_CLOCK_CHECK; read++) {
      uint32_t seen = read_request();
      if((seen & SC_PICO_SCSI_LINE_REQ) != 0) {
        *lines = seen;
        return WAIT_REQUEST;
      }
      if((seen & SC_PICO_SCSI_LINE_BSY) == 0 && is_bus_free()) {
        return WAIT_BUS_FREE;
      }
    }
    if(has_deadline_passed(progress)) return WAIT_EXPIRED;
  }
}

/* Waits until the target releases REQ (it took our ACK). Returns false
 * when the deadline passed first. */
static bool IN_RAM(wait_for_request_release)(command_progress* progress) {
  for(;;) {
    for(uint32_t read = 0; read < READS_PER_CLOCK_CHECK; read++) {
      if((read_lines() & SC_PICO_SCSI_LINE_REQ) == 0) return true;
    }
    if(has_deadline_passed(progress)) return false;
  }
}

/* ---- one byte --------------------------------------------------------- */

/* Takes the byte the target offers (an in-phase; lines is the snapshot
 * that saw REQ): checks its parity when asked, asserts ACK, waits until
 * the target releases REQ, releases ACK. Returns false when the deadline
 * passed first (ACK is released then too). */
static bool IN_RAM(receive_byte)(command_progress* progress, uint32_t lines) {
  if(progress->command->check_parity && is_parity_good(lines) == false) {
    progress->has_parity_error = true;
  }
  drive_control(SC_PICO_SCSI_LINE_ACK);
  bool is_taken = wait_for_request_release(progress);
  drive_control(0);
  return is_taken;
}

/* Hands the target one byte (an out-phase): puts it on the data bus with
 * parity, waits a deskew and a cable skew delay so the lines settle
 * before ACK (the target reads them when ACK arrives), asserts ACK, waits
 * until the target releases REQ, releases the data bus and ACK. Returns
 * false when the deadline passed first. */
static bool IN_RAM(send_byte)(command_progress* progress, uint8_t byte) {
  drive_data(add_parity(byte));
  delay_ns(DESKEW_DELAY_NS + CABLE_SKEW_DELAY_NS);
  drive_control(SC_PICO_SCSI_LINE_ACK);
  bool is_taken = wait_for_request_release(progress);
  release_data();
  drive_control(0);
  return is_taken;
}

/* The target broke the protocol. Not counted while recovering: those
 * bytes are dummies anyway. */
static void IN_RAM(note_protocol_error)(command_progress* progress) {
  if(progress->is_recovering == false) progress->has_protocol_error = true;
}

/* DATA IN. A byte beyond the buffer (or while recovering) is taken and
 * dropped. Bytes that fit are moved in a run: after each one, if the
 * target's next REQ is already there and still names DATA IN, the next
 * byte follows at once, without the trip back through wait_for_request
 * and move_byte. Anything else (no REQ yet, another phase, a full buffer)
 * ends the run, and the main loop reads the bus again: no byte is taken
 * twice or skipped, and every byte's phase is still checked. Scan data
 * is all DATA IN, so this loop sets the rate (see sc_pico_scsi_bus.c).
 * Returns false when the deadline passed inside a handshake. */
static bool IN_RAM(move_data_in_bytes)(command_progress* progress,
                                       uint32_t lines) {
  const sc_pico_scsi_command* command = progress->command;
  bool is_wanted = command->direction == SC_PICO_SCSI_DATA_IN &&
                   progress->data_index < command->data_length &&
                   progress->is_recovering == false;
  if(is_wanted == false) {
    if(progress->is_recovering == false) progress->has_overrun = true;
    return receive_byte(progress, lines);
  }

  /* The two ops of the loop, in locals: the compiler keeps them in
   * registers for the whole run. Called through bus_ops, it would reload
   * them after every call (any call could change bus_ops), which costs
   * about a third of the time per byte. */
  void* context = bus_ops->context;
  uint32_t (*read_now)(void* context) = bus_ops->read_lines;
  void (*drive_now)(void* context, uint32_t control_lines) =
    bus_ops->drive_control;

  bool is_next_ready = true;
  while(is_next_ready) {
    /* safe: the mask keeps the low 8 bits, DB0-DB7 */
    command->data_in[progress->data_index] =
      (uint8_t)(lines & SC_PICO_SCSI_LINE_DATA);
    if(command->check_parity && is_parity_good(lines) == false) {
      progress->has_parity_error = true;
    }
    /* receive_byte's handshake: ACK, the target releases REQ, ACK goes.
     * A few quick looks for the release; the deadline-checked wait only
     * when the target is slower than that. */
    drive_now(context, SC_PICO_SCSI_LINE_ACK);
    bool is_taken = false;
    for(uint32_t read = 0; is_taken == false && read < READS_PER_CLOCK_CHECK;
        read++) {
      is_taken = (read_now(context) & SC_PICO_SCSI_LINE_REQ) == 0;
    }
    if(is_taken == false) is_taken = wait_for_request_release(progress);
    drive_now(context, 0);
    if(is_taken == false) return false;
    progress->data_index++;

    /* the next REQ, read as read_request does */
    bool has_room = progress->data_index < command->data_length;
    bool has_request = false;
    for(uint32_t read = 0;
        has_room && has_request == false && read < READS_PER_CLOCK_CHECK;
        read++) {
      lines = read_now(context);
      if((lines & SC_PICO_SCSI_LINE_REQ) != 0) {
        lines = read_now(context);
        has_request = (lines & SC_PICO_SCSI_LINE_REQ) != 0;
      }
    }
    is_next_ready = has_request && get_phase(lines) == PHASE_DATA_IN;
  }
  return true;
}

static bool IN_RAM(move_data_out_byte)(command_progress* progress) {
  const sc_pico_scsi_command* command = progress->command;
  bool is_wanted = command->direction == SC_PICO_SCSI_DATA_OUT &&
                   progress->data_index < command->data_length &&
                   progress->is_recovering == false;
  uint8_t byte = 0;
  if(is_wanted) {
    byte = command->data_out[progress->data_index];
  } else if(progress->is_recovering == false) {
    progress->has_overrun = true;
  }
  bool is_taken = send_byte(progress, byte);
  if(is_taken && is_wanted) progress->data_index++;
  return is_taken;
}

static bool IN_RAM(move_command_byte)(command_progress* progress) {
  const sc_pico_scsi_command* command = progress->command;
  bool is_wanted = progress->cdb_index < command->cdb_length &&
                   progress->is_recovering == false;
  uint8_t byte = 0;
  if(is_wanted) {
    byte = command->cdb[progress->cdb_index];
  } else {
    /* a second COMMAND phase, or a longer CDB than we were given */
    note_protocol_error(progress);
  }
  bool is_taken = send_byte(progress, byte);
  if(is_taken && is_wanted) progress->cdb_index++;
  return is_taken;
}

static bool IN_RAM(move_status_byte)(command_progress* progress,
                                     uint32_t lines) {
  if(progress->has_status) note_protocol_error(progress);
  /* safe: the mask keeps the low 8 bits */
  progress->result.status = (uint8_t)(lines & SC_PICO_SCSI_LINE_DATA);
  progress->has_status = true;
  return receive_byte(progress, lines);
}

static message_kind IN_RAM(classify_message)(uint8_t message) {
  if(message == MESSAGE_COMMAND_COMPLETE) return MESSAGE_KIND_COMMAND_COMPLETE;
  if(message == MESSAGE_EXTENDED) return MESSAGE_KIND_EXTENDED;
  if(message == MESSAGE_SAVE_DATA_POINTER) {
    return MESSAGE_KIND_SAVE_DATA_POINTER;
  }
  if(message == MESSAGE_RESTORE_POINTERS) return MESSAGE_KIND_RESTORE_POINTERS;
  if(message >= MESSAGE_TWO_BYTE_FIRST && message <= MESSAGE_TWO_BYTE_LAST) {
    return MESSAGE_KIND_TWO_BYTE;
  }
  return MESSAGE_KIND_IGNORED;
}

/* Acts on one MESSAGE IN byte the target has handed over. Bytes inside
 * an extended or two-byte message are only counted off, so that (say) an
 * extended message's 0x03 is not taken for RESTORE POINTERS. */
static void IN_RAM(handle_message)(command_progress* progress,
                                   uint8_t message) {
  if(progress->is_extended_length_next) {
    progress->is_extended_length_next = false;
    progress->message_bytes_left = message;
    if(message == 0) {
      progress->message_bytes_left = EXTENDED_MESSAGE_LENGTH_OF_ZERO;
    }
    return;
  }
  if(progress->message_bytes_left > 0) {
    progress->message_bytes_left--;
    return;
  }
  switch(classify_message(message)) {
    case MESSAGE_KIND_COMMAND_COMPLETE:
      progress->has_command_complete = true;
      break;
    case MESSAGE_KIND_EXTENDED:
      progress->is_extended_length_next = true;
      break;
    case MESSAGE_KIND_TWO_BYTE:
      progress->message_bytes_left = 1;
      break;
    case MESSAGE_KIND_SAVE_DATA_POINTER:
      if(progress->is_recovering == false) {
        progress->saved_data_index = progress->data_index;
      }
      break;
    case MESSAGE_KIND_RESTORE_POINTERS:
      /* the command and data pointers go back; the command pointer's
       * saved place is always the CDB's start */
      if(progress->is_recovering == false) {
        progress->data_index = progress->saved_data_index;
        progress->cdb_index = 0;
      }
      break;
    case MESSAGE_KIND_IGNORED:
      break;
  }
}

static bool IN_RAM(move_message_in_byte)(command_progress* progress,
                                         uint32_t lines) {
  /* safe: the mask keeps the low 8 bits */
  uint8_t message = (uint8_t)(lines & SC_PICO_SCSI_LINE_DATA);
  progress->result.last_message = message;
  bool is_taken = receive_byte(progress, lines);
  if(is_taken) handle_message(progress, message);
  return is_taken;
}

/* Moves the one byte the target's REQ asks for, in the phase the lines
 * name: the phase is checked for every byte, so a target that ends a
 * data phase early never has its STATUS or MESSAGE byte taken for data.
 * Returns false when the deadline passed inside the handshake. */
static bool IN_RAM(move_byte)(command_progress* progress, uint32_t lines) {
  bus_phase phase = get_phase(lines);
  if(phase != PHASE_MESSAGE_IN) {
    /* a message cut off by a phase change is over */
    progress->is_extended_length_next = false;
    progress->message_bytes_left = 0;
  }
  switch(phase) {
    case PHASE_DATA_OUT:
      return move_data_out_byte(progress);
    case PHASE_DATA_IN:
      return move_data_in_bytes(progress, lines);
    case PHASE_COMMAND:
      return move_command_byte(progress);
    case PHASE_STATUS:
      return move_status_byte(progress, lines);
    case PHASE_MESSAGE_OUT:
      /* We never assert ATN, so the target should not ask. NO OPERATION
       * is the message for "nothing to say". */
      note_protocol_error(progress);
      return send_byte(progress, MESSAGE_NO_OPERATION);
    case PHASE_MESSAGE_IN:
      return move_message_in_byte(progress, lines);
    case PHASE_RESERVED_OUT:
      note_protocol_error(progress);
      return send_byte(progress, 0);
    case PHASE_RESERVED_IN:
      note_protocol_error(progress);
      return receive_byte(progress, lines);
  }
  /* not reached: the switch covers every phase */
  return false;
}

/* ---- one command ------------------------------------------------------ */

/* The deadline passed, waiting for REQ or inside a handshake. The first
 * time: release everything we drive and keep handshaking dummy bytes
 * until the target lets go of BSY, for at most RECOVERY_LIMIT_US. The
 * second time: give up. Returns true when the command should stop. */
static bool IN_RAM(handle_expiry)(command_progress* progress) {
  release_data();
  drive_control(0);
  if(progress->is_recovering) return true;
  progress->is_recovering = true;
  start_deadline(progress, RECOVERY_LIMIT_US);
  return false;
}

/* The information transfer phases: one byte per REQ, until bus free or
 * the recovery gives up. */
static void LOOP_IN_RAM(run_phases)(command_progress* progress) {
  bool is_done = false;
  while(is_done == false) {
    uint32_t lines = 0;
    switch(wait_for_request(progress, &lines)) {
      case WAIT_REQUEST:
        if(move_byte(progress, lines) == false) {
          is_done = handle_expiry(progress);
        }
        break;
      case WAIT_BUS_FREE:
        is_done = true;
        break;
      case WAIT_EXPIRED:
        is_done = handle_expiry(progress);
        break;
    }
  }
}

/* Selection without arbitration: both IDs on the data bus, SEL, then the
 * target answers with BSY. Returns true when it did. */
static bool select_target(uint8_t target_id) {
  /* one data line per ID: bit n asserted for ID n */
  uint8_t ids = (uint8_t)((1u << SC_PICO_SCSI_OWN_ID) | (1u << target_id));
  drive_data(add_parity(ids));
  delay_ns(2 * DESKEW_DELAY_NS);
  drive_control(SC_PICO_SCSI_LINE_SEL);

  uint32_t started_us = now_us();
  bool has_answered = false;
  while(has_answered == false && now_us() - started_us < SELECTION_TIMEOUT_US) {
    has_answered = (read_lines() & SC_PICO_SCSI_LINE_BSY) != 0;
  }
  if(has_answered) {
    /* two deskew delays after BSY, SEL goes, and the data bus with it */
    delay_ns(2 * DESKEW_DELAY_NS);
    drive_control(0);
    release_data();
    return true;
  }

  /* The selection time-out procedure without RST: release the data bus
   * but keep SEL for a selection abort time and two deskew delays. A
   * target that asserts BSY in that window still has its selection;
   * otherwise SEL goes too and the bus is free again. */
  release_data();
  delay_ns(SELECTION_ABORT_TIME_US * 1000u + 2 * DESKEW_DELAY_NS);
  has_answered = (read_lines() & SC_PICO_SCSI_LINE_BSY) != 0;
  drive_control(0);
  return has_answered;
}

static bool is_command_valid(const sc_pico_scsi_command* command) {
  if(bus_ops == NULL) return false;
  if(command->target_id >= SC_PICO_SCSI_OWN_ID) return false;
  if(command->cdb_length == 0) return false;
  if(command->cdb_length > SC_PICO_SCSI_CDB_MAX) return false;
  if(command->timeout_ms > SC_PICO_SCSI_MAX_TIMEOUT_MS) return false;
  bool has_data = command->data_length > 0;
  switch(command->direction) {
    case SC_PICO_SCSI_DATA_NONE:
      return true;
    case SC_PICO_SCSI_DATA_IN:
      return has_data == false || command->data_in != NULL;
    case SC_PICO_SCSI_DATA_OUT:
      return has_data == false || command->data_out != NULL;
  }
  /* a direction number outside the enum (from a bad request) */
  return false;
}

static sc_pico_scsi_outcome decide_outcome(const command_progress* progress) {
  if(progress->is_recovering) return SC_PICO_SCSI_TIMEOUT;
  if(progress->has_parity_error) return SC_PICO_SCSI_PARITY;
  bool is_complete = progress->has_status && progress->has_command_complete;
  if(progress->has_protocol_error || is_complete == false) {
    return SC_PICO_SCSI_PHASE;
  }
  if(progress->has_overrun) return SC_PICO_SCSI_OVERRUN;
  return SC_PICO_SCSI_OK;
}

/* One command without the autosense. */
static sc_pico_scsi_result run_command(const sc_pico_scsi_command* command) {
  command_progress progress;
  memset(&progress, 0, sizeof progress);
  progress.command = command;
  progress.result.status = SC_PICO_SCSI_NO_BYTE;
  progress.result.last_message = SC_PICO_SCSI_NO_BYTE;
  if(is_command_valid(command) == false) {
    progress.result.outcome = SC_PICO_SCSI_BAD_REQUEST;
    return progress.result;
  }

  uint32_t timeout_ms = command->timeout_ms;
  if(timeout_ms == 0) timeout_ms = SC_PICO_SCSI_DEFAULT_TIMEOUT_MS;
  /* safe: at most SC_PICO_SCSI_MAX_TIMEOUT_MS * 1000 = 3.6e9 < 2^32 */
  uint32_t timeout_us = timeout_ms * 1000u;
  start_deadline(&progress, timeout_us);
  if(wait_for_bus_free(&progress) == false) {
    progress.result.outcome = SC_PICO_SCSI_TIMEOUT;
    return progress.result;
  }

  uint32_t started_us = now_us();
  if(select_target(command->target_id) == false) {
    progress.result.outcome = SC_PICO_SCSI_NO_SELECT;
    progress.result.elapsed_us = now_us() - started_us;
    return progress.result;
  }
  start_deadline(&progress, timeout_us);
  run_phases(&progress);
  progress.result.transferred = progress.data_index;
  progress.result.elapsed_us = now_us() - started_us;
  progress.result.outcome = decide_outcome(&progress);
  return progress.result;
}

/* The autosense: REQUEST SENSE to the same target, its data into
 * result->sense. */
static void fetch_sense(const sc_pico_scsi_command* failed,
                        sc_pico_scsi_result* result) {
  sc_pico_scsi_command request_sense;
  memset(&request_sense, 0, sizeof request_sense);
  request_sense.target_id = failed->target_id;
  request_sense.cdb_length = REQUEST_SENSE_CDB_LENGTH;
  request_sense.cdb[0] = REQUEST_SENSE;
  request_sense.cdb[REQUEST_SENSE_ALLOCATION_BYTE] = SC_PICO_SCSI_SENSE_MAX;
  request_sense.direction = SC_PICO_SCSI_DATA_IN;
  request_sense.data_in = result->sense;
  request_sense.data_length = sizeof result->sense;
  request_sense.check_parity = failed->check_parity;
  request_sense.timeout_ms = SENSE_TIMEOUT_MS;

  sc_pico_scsi_result asked = run_command(&request_sense);
  bool is_good = asked.outcome == SC_PICO_SCSI_OK &&
                 (asked.status & STATUS_CODE_MASK) == STATUS_GOOD;
  if(is_good == false) {
    memset(result->sense, 0, sizeof result->sense);
    return;
  }
  /* safe: at most sizeof result->sense (32) bytes were asked for */
  result->sense_length = (uint8_t)asked.transferred;
}

/* ---- public ----------------------------------------------------------- */

void sc_pico_scsi_init(const sc_pico_scsi_bus_ops* new_bus_ops) {
  bus_ops = new_bus_ops;
  if(bus_ops == NULL) return;
  drive_control(0);
  release_data();
}

bool sc_pico_scsi_is_bus_idle(void) {
  if(bus_ops == NULL) return false;
  return is_bus_free();
}

sc_pico_scsi_result sc_pico_scsi_run(const sc_pico_scsi_command* command) {
  sc_pico_scsi_result result = run_command(command);
  /* A timed-out command's status (if one came while recovering) is not
   * worth a second command on a bus that may still be stuck. */
  bool is_check_condition =
    result.outcome != SC_PICO_SCSI_TIMEOUT &&
    result.status != SC_PICO_SCSI_NO_BYTE &&
    (result.status & STATUS_CODE_MASK) == STATUS_CHECK_CONDITION;
  if(command->autosense && is_check_condition) fetch_sense(command, &result);
  return result;
}
