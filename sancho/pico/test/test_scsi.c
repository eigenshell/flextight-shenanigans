/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_scsi against a simulated target on the bus ops. The target is
 * a state machine stepped after every op: it sees the lines the
 * initiator drives, answers selection, and runs a script of phases byte
 * by byte with the REQ/ACK handshake. Time is simulated (1 us per bus
 * read, plus every delay), so the 10 s recovery runs in a moment.
 * The bus also polices the initiator: data bus contention, data driven
 * while I/O is asserted, ACK without REQ, data not set up before ACK,
 * bad parity on our bytes, SEL on a busy bus or without both IDs. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_pico_scsi.h"
#include "test/ftest.h"

/* ---- the simulated bus and target ------------------------------------ */

/* simulated time per read_lines, in ns */
#define NS_PER_READ 1000u
/* the simulated target's SCSI ID */
#define TARGET_ID 3
/* the target asserts BSY this long after it sees its selection */
#define TARGET_SELECT_NS 3000u
/* the target holds a new phase this long before REQ (a bus settle) */
#define TARGET_SETTLE_NS 400u
/* with ringing, the real next REQ comes this long after ACK goes */
#define RINGING_GAP_NS 5000u
/* what the data lines carry while REQ rings */
#define RINGING_JUNK 0x1a5u
/* our data must be on the bus this long before ACK (deskew + cable skew) */
#define ACK_SETUP_NS 55u
#define NS_PER_US 1000u
#define NS_PER_MS 1000000u
#define NS_PER_S 1000000000ull
#define PARTS_MAX 12
#define SCRIPTS_MAX 3
#define PHASE_LINES \
  (SC_PICO_SCSI_LINE_MSG | SC_PICO_SCSI_LINE_CD | SC_PICO_SCSI_LINE_IO)
/* the lines the Desktop board can read in initiator mode */
#define READABLE_TARGET_LINES \
  (SC_PICO_SCSI_LINE_BSY |    \
   SC_PICO_SCSI_LINE_REQ |    \
   SC_PICO_SCSI_LINE_MSG |    \
   SC_PICO_SCSI_LINE_CD |     \
   SC_PICO_SCSI_LINE_IO)

/* MSG = 4, C/D = 2, I/O = 1, as the standard numbers them */
typedef enum {
  FAKE_DATA_OUT = 0,
  FAKE_DATA_IN = 1,
  FAKE_COMMAND = 2,
  FAKE_STATUS = 3,
  FAKE_RESERVED_OUT = 4,
  FAKE_RESERVED_IN = 5,
  FAKE_MESSAGE_OUT = 6,
  FAKE_MESSAGE_IN = 7
} fake_phase;

/* One stretch of a target's script: length bytes in one phase. */
typedef struct target_part {
  /* the phase the target asserts */
  fake_phase phase;
  /* bytes in this stretch */
  uint32_t length;
  /* in-phases: what the target sends; NULL: byte i is pattern_byte(i) */
  const uint8_t* bytes;
  /* out-phases: where the target keeps what it got; NULL: dropped */
  uint8_t* received;
  /* stall before byte stall_at for stall_ns */
  bool has_stall;
  uint32_t stall_at;
  uint64_t stall_ns;
  /* in-phases: byte bad_parity_at goes out with the wrong parity */
  bool has_bad_parity;
  uint32_t bad_parity_at;
  /* after our ACK of byte hold_request_at, REQ stays asserted forever */
  bool holds_request;
  uint32_t hold_request_at;
} target_part;

/* What the target does for one selection. */
typedef struct target_script {
  /* the stretches, in order */
  target_part parts[PARTS_MAX];
  /* stretches used */
  uint32_t part_count;
  /* at the end keep BSY instead of going bus free */
  bool keeps_busy_at_end;
  /* REQ rings: after every ACK goes, one bus read sees REQ asserted
   * (with junk on the data lines) before the target's real next REQ */
  bool rings;
} target_script;

typedef enum {
  /* bus free, waiting for SEL with our ID */
  TARGET_WAIT_SELECTION,
  /* BSY asserted, waiting for the initiator to release SEL */
  TARGET_SELECTED,
  /* setting up the next byte (or bus free after the script) */
  TARGET_NEXT_BYTE,
  /* REQ asserted, waiting for ACK */
  TARGET_WAIT_ACK,
  /* REQ released, waiting for ACK to go */
  TARGET_WAIT_ACK_RELEASE,
  /* frozen with its lines as they are, forever */
  TARGET_STUCK
} target_state;

typedef struct fake_bus {
  /* simulated time */
  uint64_t now_ns;
  /* the initiator drives the data bus, with these lines asserted */
  bool initiator_drives_data;
  uint32_t initiator_data;
  /* when the initiator's data last changed */
  uint64_t initiator_data_since_ns;
  /* SEL / ACK as the initiator drives them */
  uint32_t initiator_control;
  /* BSY, REQ, MSG, C/D, I/O as the target drives them */
  uint32_t target_lines;
  /* the target drives the data bus, with these lines asserted */
  bool target_drives_data;
  uint32_t target_data;
  /* the target's ID; -1: no target on the bus */
  int32_t target_id;
  /* one script per selection, in order */
  target_script scripts[SCRIPTS_MAX];
  uint32_t script_count;
  uint32_t script_index;
  /* where the target is in its script */
  target_state state;
  uint32_t part_index;
  uint32_t byte_index;
  /* the target does nothing before this */
  uint64_t ready_ns;
  /* the current part's stall has happened */
  bool has_stalled;
  /* bus reads still to see a ringing REQ */
  uint32_t ringing_reads;
  /* the target has seen its selection since selection_seen_ns */
  bool is_selection_seen;
  uint64_t selection_seen_ns;
  /* times the target was selected / the initiator asserted SEL */
  uint32_t selections;
  uint32_t sel_assertions;
  /* calls of the idle op */
  uint32_t idle_calls;
  /* broken rules, and the first one in words */
  uint32_t violations;
  char first_violation[160];
} fake_bus;

static fake_bus g_bus;
static sc_pico_scsi_bus_ops g_ops;

static void note_violation(fake_bus* bus, const char* what) {
  if(bus->violations == 0) {
    snprintf(bus->first_violation, sizeof bus->first_violation,
             "%s (at %llu ns)", what, (unsigned long long)bus->now_ns);
  }
  bus->violations++;
}

static uint8_t pattern_byte(uint32_t index) {
  return (uint8_t)(index * 7u + 1u);
}

static bool has_odd_parity(uint32_t lines) {
  uint32_t ones = 0;
  for(uint32_t bit = 0; bit < 9; bit++) ones += (lines >> bit) & 1u;
  return ones % 2 == 1;
}

static uint32_t with_parity(uint8_t byte, bool is_wrong) {
  uint32_t lines = byte;
  if(has_odd_parity(lines) == false) lines |= SC_PICO_SCSI_LINE_PARITY;
  if(is_wrong) lines ^= SC_PICO_SCSI_LINE_PARITY;
  return lines;
}

static uint32_t lines_of_phase(fake_phase phase) {
  uint32_t lines = 0;
  if((phase & 4) != 0) lines |= SC_PICO_SCSI_LINE_MSG;
  if((phase & 2) != 0) lines |= SC_PICO_SCSI_LINE_CD;
  if((phase & 1) != 0) lines |= SC_PICO_SCSI_LINE_IO;
  return lines;
}

static bool is_in_phase(fake_phase phase) { return (phase & 1) != 0; }

static bool step_selection(fake_bus* bus) {
  if(bus->target_id < 0 || bus->script_index >= bus->script_count) {
    return false;
  }
  bool is_mine = (bus->initiator_control & SC_PICO_SCSI_LINE_SEL) != 0 &&
                 bus->initiator_drives_data &&
                 (bus->initiator_data & (1u << bus->target_id)) != 0;
  if(is_mine == false) {
    bus->is_selection_seen = false;
    return false;
  }
  if(bus->is_selection_seen == false) {
    bus->is_selection_seen = true;
    bus->selection_seen_ns = bus->now_ns;
    return false;
  }
  if(bus->now_ns - bus->selection_seen_ns < TARGET_SELECT_NS) return false;
  if((bus->initiator_data & (1u << 7)) == 0) {
    note_violation(bus, "selection without the initiator's ID");
  }
  if(has_odd_parity(bus->initiator_data) == false) {
    note_violation(bus, "selection IDs with bad parity");
  }
  bus->target_lines = SC_PICO_SCSI_LINE_BSY;
  bus->state = TARGET_SELECTED;
  bus->selections++;
  return true;
}

static bool step_next_byte(fake_bus* bus) {
  const target_script* script = &bus->scripts[bus->script_index];
  if(bus->part_index == script->part_count) {
    if(script->keeps_busy_at_end) {
      bus->state = TARGET_STUCK;
      return true;
    }
    /* bus free */
    bus->target_lines = 0;
    bus->target_drives_data = false;
    bus->state = TARGET_WAIT_SELECTION;
    bus->is_selection_seen = false;
    bus->script_index++;
    return true;
  }
  const target_part* part = &script->parts[bus->part_index];
  if(part->has_stall &&
     bus->byte_index == part->stall_at &&
     bus->has_stalled == false) {
    bus->has_stalled = true;
    bus->ready_ns = bus->now_ns + part->stall_ns;
    return true;
  }
  if(bus->now_ns < bus->ready_ns) return false;
  uint32_t phase_lines = lines_of_phase(part->phase);
  if((bus->target_lines & PHASE_LINES) != phase_lines) {
    bus->target_lines = (bus->target_lines & ~PHASE_LINES) | phase_lines;
    bus->ready_ns = bus->now_ns + TARGET_SETTLE_NS;
    return true;
  }
  if(is_in_phase(part->phase)) {
    uint8_t byte = pattern_byte(bus->byte_index);
    if(part->bytes != NULL) byte = part->bytes[bus->byte_index];
    bool is_wrong =
      part->has_bad_parity && bus->byte_index == part->bad_parity_at;
    bus->target_data = with_parity(byte, is_wrong);
    bus->target_drives_data = true;
  }
  bus->target_lines |= SC_PICO_SCSI_LINE_REQ;
  bus->state = TARGET_WAIT_ACK;
  return true;
}

static bool step_ack(fake_bus* bus) {
  if((bus->initiator_control & SC_PICO_SCSI_LINE_ACK) == 0) return false;
  const target_part* part =
    &bus->scripts[bus->script_index].parts[bus->part_index];
  if(is_in_phase(part->phase) == false) {
    if(bus->initiator_drives_data == false) {
      note_violation(bus, "ACK in an out-phase without data");
    } else {
      if(has_odd_parity(bus->initiator_data) == false) {
        note_violation(bus, "initiator byte with bad parity");
      }
      if(part->received != NULL) {
        part->received[bus->byte_index] = (uint8_t)bus->initiator_data;
      }
    }
  }
  if(part->holds_request && bus->byte_index == part->hold_request_at) {
    bus->state = TARGET_STUCK;
    return true;
  }
  bus->target_lines &= ~SC_PICO_SCSI_LINE_REQ;
  bus->state = TARGET_WAIT_ACK_RELEASE;
  return true;
}

static bool step_ack_release(fake_bus* bus) {
  if((bus->initiator_control & SC_PICO_SCSI_LINE_ACK) != 0) return false;
  const target_part* part =
    &bus->scripts[bus->script_index].parts[bus->part_index];
  bus->target_drives_data = false;
  if(bus->scripts[bus->script_index].rings) {
    bus->ringing_reads = 1;
    bus->ready_ns = bus->now_ns + RINGING_GAP_NS;
  }
  bus->byte_index++;
  if(bus->byte_index == part->length) {
    bus->part_index++;
    bus->byte_index = 0;
    bus->has_stalled = false;
  }
  bus->state = TARGET_NEXT_BYTE;
  return true;
}

/* One step of the target; true when it changed something. */
static bool step_target(fake_bus* bus) {
  switch(bus->state) {
    case TARGET_WAIT_SELECTION:
      return step_selection(bus);
    case TARGET_SELECTED:
      if((bus->initiator_control & SC_PICO_SCSI_LINE_SEL) != 0) return false;
      bus->part_index = 0;
      bus->byte_index = 0;
      bus->has_stalled = false;
      bus->ready_ns = bus->now_ns;
      bus->state = TARGET_NEXT_BYTE;
      return true;
    case TARGET_NEXT_BYTE:
      return step_next_byte(bus);
    case TARGET_WAIT_ACK:
      return step_ack(bus);
    case TARGET_WAIT_ACK_RELEASE:
      return step_ack_release(bus);
    case TARGET_STUCK:
      return false;
  }
  return false;
}

/* Lets the target react until it is quiet, then checks the bus rules. */
static void settle(fake_bus* bus) {
  for(uint32_t step = 0; step < 32 && step_target(bus); step++) {
  }
  if(bus->initiator_drives_data && bus->target_drives_data) {
    note_violation(bus, "data bus contention");
  }
  bool is_io = (bus->target_lines & SC_PICO_SCSI_LINE_IO) != 0;
  if(bus->initiator_drives_data && is_io) {
    note_violation(bus, "initiator drives data while I/O is asserted");
  }
}

static uint32_t fake_read_lines(void* context) {
  fake_bus* bus = context;
  bus->now_ns += NS_PER_READ;
  settle(bus);
  uint32_t data = 0;
  if(bus->initiator_drives_data) data |= bus->initiator_data;
  if(bus->target_drives_data) data |= bus->target_data;
  uint32_t lines = data | (bus->target_lines & READABLE_TARGET_LINES);
  if(bus->ringing_reads > 0) {
    bus->ringing_reads--;
    lines |= SC_PICO_SCSI_LINE_REQ | RINGING_JUNK;
  }
  return lines;
}

static void fake_drive_data(void* context, uint32_t data_lines) {
  fake_bus* bus = context;
  if(bus->initiator_drives_data == false || bus->initiator_data != data_lines) {
    bus->initiator_data_since_ns = bus->now_ns;
  }
  bus->initiator_drives_data = true;
  bus->initiator_data = data_lines;
  settle(bus);
}

static void fake_release_data(void* context) {
  fake_bus* bus = context;
  bus->initiator_drives_data = false;
  settle(bus);
}

static void fake_drive_control(void* context, uint32_t control_lines) {
  fake_bus* bus = context;
  uint32_t rising = control_lines & ~bus->initiator_control;
  if((rising & SC_PICO_SCSI_LINE_SEL) != 0) {
    bus->sel_assertions++;
    if((bus->target_lines & SC_PICO_SCSI_LINE_BSY) != 0) {
      note_violation(bus, "SEL while BSY is asserted");
    }
    if(bus->initiator_drives_data == false) {
      note_violation(bus, "SEL without IDs on the data bus");
    }
  }
  if((rising & SC_PICO_SCSI_LINE_ACK) != 0) {
    if((bus->target_lines & SC_PICO_SCSI_LINE_REQ) == 0) {
      note_violation(bus, "ACK without REQ");
    }
    bool is_out = (bus->target_lines & SC_PICO_SCSI_LINE_IO) == 0;
    bool is_set_up = bus->initiator_drives_data &&
                     bus->now_ns - bus->initiator_data_since_ns >= ACK_SETUP_NS;
    if(is_out && is_set_up == false) {
      note_violation(bus, "ACK before the data was set up");
    }
  }
  bus->initiator_control = control_lines;
  settle(bus);
}

static uint32_t fake_now_us(void* context) {
  fake_bus* bus = context;
  /* the real clock is 32 bits of microseconds too */
  return (uint32_t)(bus->now_ns / NS_PER_US);
}

static void fake_delay_ns(void* context, uint32_t delay_ns) {
  fake_bus* bus = context;
  bus->now_ns += delay_ns;
  settle(bus);
}

static void fake_idle(void* context) {
  fake_bus* bus = context;
  bus->idle_calls++;
}

/* A fresh bus with the target at TARGET_ID and no script yet. */
static void start_bus(void) {
  memset(&g_bus, 0, sizeof g_bus);
  g_bus.target_id = TARGET_ID;
  /* start the clock just below its 32-bit wrap, so every test runs
   * across it */
  g_bus.now_ns = (uint64_t)(UINT32_MAX - 500000u) * NS_PER_US;
  memset(&g_ops, 0, sizeof g_ops);
  g_ops.context = &g_bus;
  g_ops.read_lines = fake_read_lines;
  g_ops.drive_data = fake_drive_data;
  g_ops.release_data = fake_release_data;
  g_ops.drive_control = fake_drive_control;
  g_ops.now_us = fake_now_us;
  g_ops.delay_ns = fake_delay_ns;
  g_ops.idle = fake_idle;
  sc_pico_scsi_init(&g_ops);
}

static target_script* new_script(void) {
  CHECK(g_bus.script_count < SCRIPTS_MAX);
  target_script* script = &g_bus.scripts[g_bus.script_count];
  g_bus.script_count++;
  return script;
}

static target_part* add_part(target_script* script, fake_phase phase,
                             uint32_t length) {
  CHECK(script->part_count < PARTS_MAX);
  target_part* part = &script->parts[script->part_count];
  script->part_count++;
  memset(part, 0, sizeof *part);
  part->phase = phase;
  part->length = length;
  return part;
}

static void add_in(target_script* script, fake_phase phase,
                   const uint8_t* bytes, uint32_t length) {
  add_part(script, phase, length)->bytes = bytes;
}

static void add_out(target_script* script, fake_phase phase, uint8_t* received,
                    uint32_t length) {
  add_part(script, phase, length)->received = received;
}

static const uint8_t STATUS_GOOD[1] = {0x00};
static const uint8_t STATUS_CHECK[1] = {0x02};
static const uint8_t COMMAND_COMPLETE[1] = {0x00};

static void add_status_and_complete(target_script* script,
                                    const uint8_t* status) {
  add_in(script, FAKE_STATUS, status, 1);
  add_in(script, FAKE_MESSAGE_IN, COMMAND_COMPLETE, 1);
}

static sc_pico_scsi_command make_command(const uint8_t* cdb,
                                         uint8_t cdb_length) {
  sc_pico_scsi_command command;
  memset(&command, 0, sizeof command);
  command.target_id = TARGET_ID;
  command.cdb_length = cdb_length;
  memcpy(command.cdb, cdb, cdb_length);
  command.direction = SC_PICO_SCSI_DATA_NONE;
  command.check_parity = true;
  command.timeout_ms = 1000;
  return command;
}

static bool is_bus_clean(void) {
  if(g_bus.violations != 0) {
    fprintf(stderr, "bus rule broken: %s\n", g_bus.first_violation);
  }
  return g_bus.violations == 0 &&
         g_bus.initiator_control == 0 &&
         g_bus.initiator_drives_data == false;
}

/* ---- the tests -------------------------------------------------------- */

static const uint8_t INQUIRY_CDB[6] = {0x12, 0, 0, 0, 96, 0};
static const uint8_t TEST_UNIT_READY_CDB[6] = {0, 0, 0, 0, 0, 0};
static const uint8_t WRITE_BUFFER_CDB[10] = {0x3b, 0x02, 0,    0, 0,
                                             0,    0,    0x10, 0, 0};

static void test_not_initialised(void) {
  sc_pico_scsi_command command = make_command(TEST_UNIT_READY_CDB, 6);
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);
  CHECK(result.outcome == SC_PICO_SCSI_BAD_REQUEST);
  CHECK(sc_pico_scsi_is_bus_idle() == false);
}

static void test_inquiry(void) {
  start_bus();
  uint8_t answer[36];
  memcpy(answer, "\x06\x00\x02\x02\x1f\x00\x00\x00Imacon  Flextight", 25);
  for(uint32_t i = 25; i < sizeof answer; i++) answer[i] = (uint8_t)i;
  uint8_t cdb_got[6] = {0};
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, cdb_got, 6);
  add_in(script, FAKE_DATA_IN, answer, sizeof answer);
  add_status_and_complete(script, STATUS_GOOD);

  uint8_t buffer[36];
  sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
  command.cdb[4] = sizeof buffer;
  command.direction = SC_PICO_SCSI_DATA_IN;
  command.data_in = buffer;
  command.data_length = sizeof buffer;
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);

  CHECK(result.outcome == SC_PICO_SCSI_OK);
  CHECK(result.status == 0x00);
  CHECK(result.last_message == 0x00);
  CHECK(result.transferred == sizeof answer);
  CHECK(memcmp(buffer, answer, sizeof answer) == 0);
  CHECK(memcmp(cdb_got, command.cdb, 6) == 0);
  CHECK(result.sense_length == 0);
  CHECK(result.elapsed_us > 0 && result.elapsed_us < 1000);
  CHECK(g_bus.selections == 1);
  CHECK(is_bus_clean());
  CHECK(sc_pico_scsi_is_bus_idle());
}

/* a 4 KiB data-out, as one of the microcode's chunks */
static void test_data_out_4k(void) {
  start_bus();
  static uint8_t chunk[4096];
  static uint8_t got[4096];
  for(uint32_t i = 0; i < sizeof chunk; i++) chunk[i] = (uint8_t)(i ^ 0x5a);
  memset(got, 0, sizeof got);
  uint8_t cdb_got[10] = {0};
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, cdb_got, 10);
  add_out(script, FAKE_DATA_OUT, got, sizeof got);
  add_status_and_complete(script, STATUS_GOOD);

  sc_pico_scsi_command command = make_command(WRITE_BUFFER_CDB, 10);
  command.direction = SC_PICO_SCSI_DATA_OUT;
  command.data_out = chunk;
  command.data_length = sizeof chunk;
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);

  CHECK(result.outcome == SC_PICO_SCSI_OK);
  CHECK(result.status == 0x00);
  CHECK(result.transferred == sizeof chunk);
  CHECK(memcmp(got, chunk, sizeof chunk) == 0);
  CHECK(memcmp(cdb_got, WRITE_BUFFER_CDB, 10) == 0);
  CHECK(is_bus_clean());
  CHECK(sc_pico_scsi_is_bus_idle());
}

/* the target sends 36 of 96 bytes: a short count with good status, and
 * the STATUS and MESSAGE bytes never land in the buffer */
static void test_short_data_in(void) {
  start_bus();
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_in(script, FAKE_DATA_IN, NULL, 36);
  add_status_and_complete(script, STATUS_GOOD);

  uint8_t buffer[96];
  memset(buffer, 0xee, sizeof buffer);
  sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
  command.direction = SC_PICO_SCSI_DATA_IN;
  command.data_in = buffer;
  command.data_length = sizeof buffer;
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);

  CHECK(result.outcome == SC_PICO_SCSI_OK);
  CHECK(result.status == 0x00);
  CHECK(result.transferred == 36);
  for(uint32_t i = 0; i < 36; i++) CHECK(buffer[i] == pattern_byte(i));
  for(uint32_t i = 36; i < sizeof buffer; i++) CHECK(buffer[i] == 0xee);
  CHECK(is_bus_clean());
}

static void test_check_condition_autosense(void) {
  static const uint8_t sense[18] = {0x70, 0, 0x05, 0,    0, 0, 0, 10, 0,
                                    0,    0, 0,    0x24, 0, 0, 0, 0,  0};
  static const uint8_t request_sense_cdb[6] = {0x03, 0, 0, 0, 32, 0};
  for(uint32_t round = 0; round < 2; round++) {
    bool is_autosense = round == 0;
    start_bus();
    target_script* failing = new_script();
    add_out(failing, FAKE_COMMAND, NULL, 6);
    add_status_and_complete(failing, STATUS_CHECK);
    uint8_t cdb_got[6] = {0};
    target_script* sensing = new_script();
    add_out(sensing, FAKE_COMMAND, cdb_got, 6);
    add_in(sensing, FAKE_DATA_IN, sense, sizeof sense);
    add_status_and_complete(sensing, STATUS_GOOD);

    sc_pico_scsi_command command = make_command(TEST_UNIT_READY_CDB, 6);
    command.autosense = is_autosense;
    sc_pico_scsi_result result = sc_pico_scsi_run(&command);

    CHECK(result.outcome == SC_PICO_SCSI_OK);
    CHECK(result.status == 0x02);
    CHECK(result.last_message == 0x00);
    CHECK(is_bus_clean());
    if(is_autosense) {
      CHECK(g_bus.selections == 2);
      CHECK(memcmp(cdb_got, request_sense_cdb, 6) == 0);
      CHECK(result.sense_length == sizeof sense);
      CHECK(memcmp(result.sense, sense, sizeof sense) == 0);
    } else {
      CHECK(g_bus.selections == 1);
      CHECK(result.sense_length == 0);
    }
  }
}

static void test_selection_timeout(void) {
  start_bus();
  g_bus.target_id = -1;
  sc_pico_scsi_command command = make_command(TEST_UNIT_READY_CDB, 6);
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);
  CHECK(result.outcome == SC_PICO_SCSI_NO_SELECT);
  CHECK(result.status == SC_PICO_SCSI_NO_BYTE);
  CHECK(result.last_message == SC_PICO_SCSI_NO_BYTE);
  /* 250 ms, then the selection abort time (200 us) with SEL held */
  CHECK(result.elapsed_us >= 250200 && result.elapsed_us < 250300);
  CHECK(g_bus.sel_assertions == 1);
  CHECK(is_bus_clean());
  CHECK(sc_pico_scsi_is_bus_idle());
}

/* The target stops for 2 s in the middle of 1000 data-in bytes, with a
 * 1 s timeout: the initiator releases the bus at 1 s and clocks the rest
 * as dummies until bus free; the bus is usable again afterwards. */
static void test_stall_then_resume(void) {
  start_bus();
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  target_part* data = add_part(script, FAKE_DATA_IN, 1000);
  data->has_stall = true;
  data->stall_at = 500;
  data->stall_ns = 2 * NS_PER_S;
  add_status_and_complete(script, STATUS_GOOD);
  target_script* next = new_script();
  add_out(next, FAKE_COMMAND, NULL, 6);
  add_status_and_complete(next, STATUS_GOOD);

  static uint8_t buffer[1000];
  sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
  command.direction = SC_PICO_SCSI_DATA_IN;
  command.data_in = buffer;
  command.data_length = sizeof buffer;
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);

  CHECK(result.outcome == SC_PICO_SCSI_TIMEOUT);
  CHECK(result.transferred == 500);
  /* the status that came while recovering is kept */
  CHECK(result.status == 0x00);
  CHECK(result.elapsed_us >= 2000000 && result.elapsed_us < 2100000);
  /* idle about every millisecond while waiting */
  CHECK(g_bus.idle_calls >= 1900);
  CHECK(is_bus_clean());
  CHECK(sc_pico_scsi_is_bus_idle());

  sc_pico_scsi_command again = make_command(TEST_UNIT_READY_CDB, 6);
  result = sc_pico_scsi_run(&again);
  CHECK(result.outcome == SC_PICO_SCSI_OK);
  CHECK(g_bus.selections == 2);
  CHECK(is_bus_clean());
}

/* The target stops for a minute: the recovery gives up after 10 s, the
 * bus stays busy, and the next command times out waiting for bus free
 * without selecting. */
static void test_stall_forever(void) {
  start_bus();
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  target_part* data = add_part(script, FAKE_DATA_IN, 100);
  data->has_stall = true;
  data->stall_at = 50;
  data->stall_ns = 60 * NS_PER_S;
  add_status_and_complete(script, STATUS_GOOD);

  uint8_t buffer[100];
  sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
  command.direction = SC_PICO_SCSI_DATA_IN;
  command.data_in = buffer;
  command.data_length = sizeof buffer;
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);

  CHECK(result.outcome == SC_PICO_SCSI_TIMEOUT);
  CHECK(result.transferred == 50);
  CHECK(result.status == SC_PICO_SCSI_NO_BYTE);
  /* 1 s timeout + 10 s recovery */
  CHECK(result.elapsed_us >= 11000000 && result.elapsed_us < 11100000);
  CHECK(is_bus_clean());
  CHECK(sc_pico_scsi_is_bus_idle() == false);

  sc_pico_scsi_command next = make_command(TEST_UNIT_READY_CDB, 6);
  next.timeout_ms = 100;
  uint64_t before_ns = g_bus.now_ns;
  result = sc_pico_scsi_run(&next);
  CHECK(result.outcome == SC_PICO_SCSI_TIMEOUT);
  CHECK(g_bus.sel_assertions == 1);
  CHECK(g_bus.now_ns - before_ns >= 100 * (uint64_t)NS_PER_MS);
  CHECK(g_bus.now_ns - before_ns < 101 * (uint64_t)NS_PER_MS);
  CHECK(is_bus_clean());
}

/* The target takes our ACK but never releases REQ: the handshake wait
 * has a deadline too. */
static void test_request_held(void) {
  start_bus();
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  target_part* data = add_part(script, FAKE_DATA_IN, 36);
  data->holds_request = true;
  data->hold_request_at = 10;
  add_status_and_complete(script, STATUS_GOOD);

  uint8_t buffer[36];
  sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
  command.direction = SC_PICO_SCSI_DATA_IN;
  command.data_in = buffer;
  command.data_length = sizeof buffer;
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);

  CHECK(result.outcome == SC_PICO_SCSI_TIMEOUT);
  CHECK(result.transferred == 10);
  CHECK(result.elapsed_us >= 11000000 && result.elapsed_us < 11100000);
  /* the only rule it may break: none (ACK only ever answers REQ) */
  CHECK(is_bus_clean());
  CHECK(sc_pico_scsi_is_bus_idle() == false);
}

/* REQ rings after every byte: the initiator reads REQ twice before it
 * believes it, so it takes no junk byte and never ACKs a ghost REQ (in
 * the DATA IN run and in the main loop alike). */
static void test_ringing_request(void) {
  start_bus();
  uint8_t cdb_got[6] = {0};
  target_script* script = new_script();
  script->rings = true;
  add_out(script, FAKE_COMMAND, cdb_got, 6);
  add_in(script, FAKE_DATA_IN, NULL, 64);
  add_status_and_complete(script, STATUS_GOOD);

  uint8_t buffer[64];
  sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
  command.direction = SC_PICO_SCSI_DATA_IN;
  command.data_in = buffer;
  command.data_length = sizeof buffer;
  sc_pico_scsi_result result = sc_pico_scsi_run(&command);

  CHECK(result.outcome == SC_PICO_SCSI_OK);
  CHECK(result.transferred == sizeof buffer);
  for(uint32_t i = 0; i < sizeof buffer; i++) {
    CHECK(buffer[i] == pattern_byte(i));
  }
  CHECK(memcmp(cdb_got, INQUIRY_CDB, 6) == 0);
  CHECK(is_bus_clean());
}

static void test_parity_error(void) {
  for(uint32_t round = 0; round < 3; round++) {
    start_bus();
    target_script* script = new_script();
    add_out(script, FAKE_COMMAND, NULL, 6);
    target_part* data = add_part(script, FAKE_DATA_IN, 64);
    target_part* status = add_part(script, FAKE_STATUS, 1);
    status->bytes = STATUS_GOOD;
    add_in(script, FAKE_MESSAGE_IN, COMMAND_COMPLETE, 1);
    /* round 0: a data byte, unchecked; 1: the same, checked; 2: the
     * status byte, checked */
    if(round < 2) {
      data->has_bad_parity = true;
      data->bad_parity_at = 10;
    } else {
      status->has_bad_parity = true;
      status->bad_parity_at = 0;
    }

    uint8_t buffer[64];
    sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
    command.direction = SC_PICO_SCSI_DATA_IN;
    command.data_in = buffer;
    command.data_length = sizeof buffer;
    command.check_parity = round > 0;
    sc_pico_scsi_result result = sc_pico_scsi_run(&command);

    if(round == 0) {
      CHECK(result.outcome == SC_PICO_SCSI_OK);
    } else {
      CHECK(result.outcome == SC_PICO_SCSI_PARITY);
    }
    CHECK(result.status == 0x00);
    CHECK(result.transferred == 64);
    CHECK(is_bus_clean());
    CHECK(sc_pico_scsi_is_bus_idle());
  }
}

/* Runs a 6-byte TEST UNIT READY-like command against script 0 and checks
 * that the bus was left clean and free. */
static sc_pico_scsi_result run_simple(sc_pico_scsi_command* command) {
  sc_pico_scsi_result result = sc_pico_scsi_run(command);
  CHECK(is_bus_clean());
  CHECK(sc_pico_scsi_is_bus_idle());
  return result;
}

static void test_unexpected_phases(void) {
  /* MESSAGE OUT without ATN: answered with NO OPERATION */
  start_bus();
  uint8_t message_got[1] = {0};
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_out(script, FAKE_MESSAGE_OUT, message_got, 1);
  add_status_and_complete(script, STATUS_GOOD);
  sc_pico_scsi_command command = make_command(TEST_UNIT_READY_CDB, 6);
  sc_pico_scsi_result result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_PHASE);
  CHECK(message_got[0] == 0x08);
  CHECK(result.status == 0x00);

  /* a reserved phase */
  start_bus();
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_in(script, FAKE_RESERVED_IN, NULL, 2);
  add_status_and_complete(script, STATUS_GOOD);
  result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_PHASE);

  /* bus free without status */
  start_bus();
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_PHASE);
  CHECK(result.status == SC_PICO_SCSI_NO_BYTE);
  CHECK(result.last_message == SC_PICO_SCSI_NO_BYTE);

  /* status, then bus free without COMMAND COMPLETE */
  start_bus();
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_in(script, FAKE_STATUS, STATUS_GOOD, 1);
  result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_PHASE);
  CHECK(result.status == 0x00);

  /* the target wants a 10-byte CDB, we have 6: zeros fill it */
  start_bus();
  uint8_t cdb_got[10];
  memset(cdb_got, 0xee, sizeof cdb_got);
  script = new_script();
  add_out(script, FAKE_COMMAND, cdb_got, 10);
  add_status_and_complete(script, STATUS_GOOD);
  result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_PHASE);
  for(uint32_t i = 6; i < 10; i++) CHECK(cdb_got[i] == 0);

  /* DATA IN on a DATA OUT command: dropped, overrun */
  start_bus();
  static uint8_t chunk[256];
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 10);
  add_in(script, FAKE_DATA_IN, NULL, 16);
  add_status_and_complete(script, STATUS_GOOD);
  sc_pico_scsi_command writing = make_command(WRITE_BUFFER_CDB, 10);
  writing.direction = SC_PICO_SCSI_DATA_OUT;
  writing.data_out = chunk;
  writing.data_length = sizeof chunk;
  result = run_simple(&writing);
  CHECK(result.outcome == SC_PICO_SCSI_OVERRUN);
  CHECK(result.transferred == 0);
  CHECK(result.status == 0x00);

  /* the target wants 16 more data-out bytes than we have: zeros */
  start_bus();
  static uint8_t got[256 + 16];
  memset(got, 0xee, sizeof got);
  for(uint32_t i = 0; i < sizeof chunk; i++) chunk[i] = (uint8_t)(i + 1);
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 10);
  add_out(script, FAKE_DATA_OUT, got, sizeof got);
  add_status_and_complete(script, STATUS_GOOD);
  result = run_simple(&writing);
  CHECK(result.outcome == SC_PICO_SCSI_OVERRUN);
  CHECK(result.transferred == sizeof chunk);
  CHECK(memcmp(got, chunk, sizeof chunk) == 0);
  for(uint32_t i = sizeof chunk; i < sizeof got; i++) CHECK(got[i] == 0);

  /* 64 data-in bytes into a 32-byte buffer: the first 32 are kept */
  start_bus();
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_in(script, FAKE_DATA_IN, NULL, 64);
  add_status_and_complete(script, STATUS_GOOD);
  uint8_t buffer[32];
  sc_pico_scsi_command reading = make_command(INQUIRY_CDB, 6);
  reading.direction = SC_PICO_SCSI_DATA_IN;
  reading.data_in = buffer;
  reading.data_length = sizeof buffer;
  result = run_simple(&reading);
  CHECK(result.outcome == SC_PICO_SCSI_OVERRUN);
  CHECK(result.transferred == sizeof buffer);
  for(uint32_t i = 0; i < sizeof buffer; i++)
    CHECK(buffer[i] == pattern_byte(i));
}

static void test_messages(void) {
  /* SAVE DATA POINTER first; after the data an extended message (SDTR,
   * 01 03 01 03 00: its 0x03 is no RESTORE POINTERS, its 0x00 no
   * COMMAND COMPLETE), NO OPERATION, a two-byte message, MESSAGE
   * REJECT; then status and COMMAND COMPLETE */
  static const uint8_t save[1] = {0x02};
  static const uint8_t extras[9] = {0x01, 0x03, 0x01, 0x03, 0x00,
                                    0x08, 0x23, 0x03, 0x07};
  start_bus();
  target_script* script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_in(script, FAKE_MESSAGE_IN, save, 1);
  add_in(script, FAKE_DATA_IN, NULL, 36);
  add_in(script, FAKE_MESSAGE_IN, extras, sizeof extras);
  add_status_and_complete(script, STATUS_GOOD);
  uint8_t buffer[96];
  sc_pico_scsi_command command = make_command(INQUIRY_CDB, 6);
  command.direction = SC_PICO_SCSI_DATA_IN;
  command.data_in = buffer;
  command.data_length = sizeof buffer;
  sc_pico_scsi_result result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_OK);
  CHECK(result.transferred == 36);
  CHECK(result.last_message == 0x00);

  /* RESTORE POINTERS: the target sends 16 bytes, goes back, sends 16
   * others in their place */
  static const uint8_t restore[1] = {0x03};
  static uint8_t second[16];
  for(uint32_t i = 0; i < sizeof second; i++) second[i] = (uint8_t)(0xa0 + i);
  start_bus();
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_in(script, FAKE_DATA_IN, NULL, 16);
  add_in(script, FAKE_MESSAGE_IN, restore, 1);
  add_in(script, FAKE_DATA_IN, second, sizeof second);
  add_status_and_complete(script, STATUS_GOOD);
  result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_OK);
  CHECK(result.transferred == 16);
  CHECK(memcmp(buffer, second, sizeof second) == 0);

  /* DISCONNECT, then bus free: we never allowed it (no IDENTIFY), and
   * no status came */
  static const uint8_t disconnect[1] = {0x04};
  start_bus();
  script = new_script();
  add_out(script, FAKE_COMMAND, NULL, 6);
  add_in(script, FAKE_MESSAGE_IN, disconnect, 1);
  result = run_simple(&command);
  CHECK(result.outcome == SC_PICO_SCSI_PHASE);
  CHECK(result.last_message == 0x04);
  CHECK(result.status == SC_PICO_SCSI_NO_BYTE);
}

static void test_bad_requests(void) {
  start_bus();
  uint8_t buffer[8];
  sc_pico_scsi_command good = make_command(INQUIRY_CDB, 6);
  good.direction = SC_PICO_SCSI_DATA_IN;
  good.data_in = buffer;
  good.data_length = sizeof buffer;

  sc_pico_scsi_command bad = good;
  bad.target_id = SC_PICO_SCSI_OWN_ID;
  CHECK(sc_pico_scsi_run(&bad).outcome == SC_PICO_SCSI_BAD_REQUEST);
  bad = good;
  bad.cdb_length = 0;
  CHECK(sc_pico_scsi_run(&bad).outcome == SC_PICO_SCSI_BAD_REQUEST);
  bad = good;
  bad.cdb_length = SC_PICO_SCSI_CDB_MAX + 1;
  CHECK(sc_pico_scsi_run(&bad).outcome == SC_PICO_SCSI_BAD_REQUEST);
  bad = good;
  bad.data_in = NULL;
  CHECK(sc_pico_scsi_run(&bad).outcome == SC_PICO_SCSI_BAD_REQUEST);
  bad = good;
  bad.direction = SC_PICO_SCSI_DATA_OUT;
  CHECK(sc_pico_scsi_run(&bad).outcome == SC_PICO_SCSI_BAD_REQUEST);
  bad = good;
  /* a direction number off the wire that is no direction */
  bad.direction = (sc_pico_scsi_direction)3;
  CHECK(sc_pico_scsi_run(&bad).outcome == SC_PICO_SCSI_BAD_REQUEST);
  bad = good;
  bad.timeout_ms = SC_PICO_SCSI_MAX_TIMEOUT_MS + 1;
  CHECK(sc_pico_scsi_run(&bad).outcome == SC_PICO_SCSI_BAD_REQUEST);
  CHECK(g_bus.sel_assertions == 0);
  CHECK(is_bus_clean());
}

int main(void) {
  /* first: before any sc_pico_scsi_init */
  test_not_initialised();
  test_inquiry();
  test_data_out_4k();
  test_short_data_in();
  test_check_condition_autosense();
  test_selection_timeout();
  test_stall_then_resume();
  test_stall_forever();
  test_request_held();
  test_ringing_request();
  test_parity_error();
  test_unexpected_phases();
  test_messages();
  test_bad_requests();
  return TEST_DONE();
}
