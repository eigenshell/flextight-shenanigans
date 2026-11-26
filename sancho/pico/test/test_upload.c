/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The microcode upload as the Pico runs it, on the host: libsancho's
 * sc_find_and_open_scanner and sc_upload_microcode, unchanged, over
 * io_scsi_pico (ftio's seam) and the initiator (sc_pico_scsi.c), against
 * a simulated scanner on the bus ops.
 *
 * The bus works as test_scsi.c's (1 us per bus read, the same line bits,
 * the same rules policed: contention, data driven under I/O, ACK without
 * REQ or before the data is set up, bad parity on our bytes, SEL on a
 * busy bus). Its target is command-driven rather than scripted: after
 * the opcode it takes as many CDB bytes as the opcode's group says, then
 * answers what the CDB asks, so the ~25 commands of a probe and an
 * upload need no script. The scanner behind it is a loader that takes
 * WRITE BUFFER chunks into its memory, runs after the 10-byte trailer,
 * answers "upload commit" to a few polls and then INQUIRY as the
 * microcode. Synthetic image only. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../ftio/io_scsi.h"
#include "ft_upload.h"
#include "io_scsi_pico.h"
#include "sancho.h"
#include "sc_firmware.h"
#include "sc_pico_scsi.h"
#include "test/ftest.h"

/* ---- the simulated bus -------------------------------------------------- */

#define NS_PER_READ 1000u
#define NS_PER_US 1000u
#define NS_PER_MS 1000000ull
/* the target asserts BSY this long after it sees its selection */
#define TARGET_SELECT_NS 3000u
/* the target holds a new phase this long before REQ */
#define TARGET_SETTLE_NS 400u
/* our data must be on the bus this long before ACK */
#define ACK_SETUP_NS 55u
/* the scanner's SCSI ID */
#define SCANNER_ID 4
#define SEGMENTS_MAX 6
#define PHASE_LINES \
  (SC_PICO_SCSI_LINE_MSG | SC_PICO_SCSI_LINE_CD | SC_PICO_SCSI_LINE_IO)
#define READABLE_TARGET_LINES \
  (SC_PICO_SCSI_LINE_BSY |    \
   SC_PICO_SCSI_LINE_REQ |    \
   SC_PICO_SCSI_LINE_MSG |    \
   SC_PICO_SCSI_LINE_CD |     \
   SC_PICO_SCSI_LINE_IO)

/* MSG = 4, C/D = 2, I/O = 1, as the standard numbers them */
typedef enum {
  PHASE_DATA_OUT = 0,
  PHASE_DATA_IN = 1,
  PHASE_COMMAND = 2,
  PHASE_STATUS = 3,
  PHASE_MESSAGE_IN = 7
} bus_phase;

/* One stretch of a command: length bytes in one phase. */
typedef struct segment {
  bus_phase phase;
  uint32_t length;
  /* in-phases: what the target sends */
  const uint8_t* in;
  /* out-phases: where the target keeps what it gets */
  uint8_t* out;
} segment;

typedef enum {
  /* bus free, waiting for SEL with our ID */
  TARGET_FREE,
  /* BSY asserted, waiting for SEL to go */
  TARGET_SELECTED,
  /* setting up the next byte (or bus free after the last) */
  TARGET_NEXT,
  /* REQ asserted, waiting for ACK */
  TARGET_WAIT_ACK,
  /* REQ released, waiting for ACK to go */
  TARGET_WAIT_ACK_RELEASE
} target_state;

/* What the scanner runs. */
typedef enum {
  /* the boot loader: takes the upload */
  SCANNER_LOADER,
  /* after the run trailer: polls answer "upload commit" a while */
  SCANNER_COMMITTING,
  /* the microcode runs */
  SCANNER_MICROCODE
} scanner_mode;

typedef struct sim {
  uint64_t now_ns;
  /* the initiator's lines */
  bool initiator_drives_data;
  uint32_t initiator_data;
  uint64_t initiator_data_since_ns;
  uint32_t initiator_control;
  /* the target's lines */
  uint32_t target_lines;
  bool target_drives_data;
  uint32_t target_data;
  /* the target's ID; -1: nothing on the bus */
  int32_t target_id;
  target_state state;
  bool is_selection_seen;
  uint64_t selection_seen_ns;
  uint64_t ready_ns;
  /* the command being run */
  segment segments[SEGMENTS_MAX];
  uint32_t segment_count;
  uint32_t segment_index;
  uint32_t byte_index;
  uint8_t cdb[16];
  uint8_t status;
  uint8_t message;
  uint8_t data_in[96];
  uint8_t data_out[FT_UPLOAD_CHUNK_BYTES + 10];
  /* the scanner */
  scanner_mode mode;
  bool sends_bad_parity;
  /* polls left answering "upload commit" after the trailer */
  uint32_t commit_polls;
  /* this chunk's WRITE BUFFER gets CHECK CONDITION; -1: none */
  int32_t failing_chunk;
  /* what the loader got: each chunk's code bytes */
  uint8_t memory[FT_UPLOAD_CHUNK_COUNT][FT_UPLOAD_CHUNK_BYTES];
  uint32_t chunk_writes[FT_UPLOAD_CHUNK_COUNT];
  /* counters */
  uint32_t selections_at[8];
  uint32_t inquiries;
  uint32_t page_reads;
  uint32_t write_buffers;
  uint32_t trailers;
  uint32_t polls;
  uint32_t sense_requests;
  uint32_t idle_calls;
  /* broken rules, and the first one in words */
  uint32_t violations;
  char first_violation[160];
} sim;

static sim g_sim;
static sc_pico_scsi_bus_ops g_ops;

static void note_violation(sim* s, const char* what) {
  if(s->violations == 0) {
    snprintf(s->first_violation, sizeof s->first_violation, "%s (at %llu ns)",
             what, (unsigned long long)s->now_ns);
  }
  s->violations++;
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

static uint32_t lines_of_phase(bus_phase phase) {
  uint32_t lines = 0;
  if((phase & 4) != 0) lines |= SC_PICO_SCSI_LINE_MSG;
  if((phase & 2) != 0) lines |= SC_PICO_SCSI_LINE_CD;
  if((phase & 1) != 0) lines |= SC_PICO_SCSI_LINE_IO;
  return lines;
}

static bool is_in_phase(bus_phase phase) { return (phase & 1) != 0; }

static void add_segment(sim* s, bus_phase phase, uint32_t length,
                        const uint8_t* in, uint8_t* out) {
  CHECK(s->segment_count < SEGMENTS_MAX);
  segment* added = &s->segments[s->segment_count];
  s->segment_count++;
  added->phase = phase;
  added->length = length;
  added->in = in;
  added->out = out;
}

/* ---- the scanner -------------------------------------------------------- */

/* the CDB's length by its opcode's group (vendor groups 6, 7: 6 bytes,
 * as the scanner's 0xdf poll and 0xdb stop) */
static uint32_t get_cdb_length(uint8_t opcode) {
  switch(opcode >> 5) {
    case 1:
    case 2:
      return 10;
    case 4:
      return 16;
    case 5:
      return 12;
    default:
      return 6;
  }
}

/* a 24-bit big-endian length at cdb[6] (READ BUFFER, WRITE BUFFER) */
static uint32_t get_length24(const uint8_t* cdb) {
  return ((uint32_t)cdb[6] << 16) | ((uint32_t)cdb[7] << 8) | cdb[8];
}

/* status, then COMMAND COMPLETE */
static void end_command(sim* s, uint8_t status) {
  s->status = status;
  s->message = 0x00;
  add_segment(s, PHASE_STATUS, 1, &s->status, NULL);
  add_segment(s, PHASE_MESSAGE_IN, 1, &s->message, NULL);
}

/* The whole CDB is in: what the scanner does with it. */
static void answer_command(sim* s) {
  static const uint8_t inquiry_head[8] = {0x06, 0x00, 0x02, 0x02,
                                          0x1f, 0,    0,    0};
  const uint8_t* cdb = s->cdb;
  memset(s->data_in, 0, sizeof s->data_in);
  switch(cdb[0]) {
    case 0x12: {
      s->inquiries++;
      const char* id = s->mode == SCANNER_MICROCODE
                         ? "Imacon  FlexTight II    M333"
                         : "Imacon  SCSI Loader     L302";
      memcpy(s->data_in, inquiry_head, sizeof inquiry_head);
      memcpy(s->data_in + 8, id, 28);
      uint32_t length = cdb[4] < 36 ? cdb[4] : 36;
      add_segment(s, PHASE_DATA_IN, length, s->data_in, NULL);
      end_command(s, 0x00);
      return;
    }
    case 0x03: {
      /* REQUEST SENSE: ILLEGAL REQUEST, INVALID FIELD IN CDB */
      s->sense_requests++;
      static const uint8_t sense[18] = {0x70, 0, 0x05, 0,    0, 0, 0, 0x0a, 0,
                                        0,    0, 0,    0x24, 0, 0, 0, 0,    0};
      memcpy(s->data_in, sense, sizeof sense);
      uint32_t length = cdb[4] < sizeof sense ? cdb[4] : sizeof sense;
      add_segment(s, PHASE_DATA_IN, length, s->data_in, NULL);
      end_command(s, 0x00);
      return;
    }
    case 0x3c: {
      s->page_reads++;
      uint32_t length = get_length24(cdb);
      CHECK(length <= sizeof s->data_in);
      for(uint32_t i = 0; i < length; i++) s->data_in[i] = (uint8_t)i;
      add_segment(s, PHASE_DATA_IN, length, s->data_in, NULL);
      end_command(s, 0x00);
      return;
    }
    case 0x3b: {
      s->write_buffers++;
      if(s->mode != SCANNER_LOADER) {
        note_violation(s, "WRITE BUFFER to a scanner not in its loader");
      }
      uint32_t length = get_length24(cdb);
      CHECK(length <= sizeof s->data_out);
      add_segment(s, PHASE_DATA_OUT, length, NULL, s->data_out);
      /* the status is decided once the data is in (data_out_done) */
      end_command(s, 0x00);
      return;
    }
    case 0xdf: {
      s->polls++;
      if(s->mode == SCANNER_COMMITTING) {
        if(s->commit_polls > 0) {
          s->commit_polls--;
          s->data_in[0] = 0x38;
          s->data_in[1] = 0xc9;
        } else {
          s->mode = SCANNER_MICROCODE;
        }
      }
      uint32_t length = cdb[4] < 2 ? cdb[4] : 2;
      add_segment(s, PHASE_DATA_IN, length, s->data_in, NULL);
      end_command(s, 0x00);
      return;
    }
    default:
      end_command(s, 0x02);
      return;
  }
}

/* A WRITE BUFFER's data is in: a chunk to its memory, or the trailer. */
static void take_data_out(sim* s, uint32_t length) {
  const uint8_t* packet = s->data_out;
  if(packet[0] == 0x01 && length == FT_UPLOAD_CHUNK_BYTES + 10) {
    /* write memory: the segment's high byte is 0x30 + the chunk */
    uint32_t chunk = (uint32_t)packet[1] - 0x30u;
    CHECK(chunk < FT_UPLOAD_CHUNK_COUNT);
    if(s->failing_chunk >= 0 && chunk == (uint32_t)s->failing_chunk) {
      s->status = 0x02;
      return;
    }
    memcpy(s->memory[chunk], packet + 10, FT_UPLOAD_CHUNK_BYTES);
    s->chunk_writes[chunk]++;
    return;
  }
  if(packet[0] == 0x00 && length == 10) {
    /* run from 3001:000E */
    static const uint8_t run[10] = {0, 0x30, 0x01, 0x00, 0x0e, 0, 0, 0, 0, 0};
    CHECK(memcmp(packet, run, sizeof run) == 0);
    s->trailers++;
    s->mode = SCANNER_COMMITTING;
    s->commit_polls = 3;
    return;
  }
  s->status = 0x02;
}

/* A segment is done: the next part of the command follows from it. */
static void finish_segment(sim* s) {
  const segment* done = &s->segments[s->segment_index];
  if(done->phase == PHASE_COMMAND && s->segment_index == 0) {
    uint32_t length = get_cdb_length(s->cdb[0]);
    add_segment(s, PHASE_COMMAND, length - 1, NULL, s->cdb + 1);
    return;
  }
  if(done->phase == PHASE_COMMAND) {
    answer_command(s);
    return;
  }
  if(done->phase == PHASE_DATA_OUT) take_data_out(s, done->length);
}

/* ---- the target's steps ------------------------------------------------- */

static bool step_selection(sim* s) {
  if(s->target_id < 0) return false;
  bool is_mine = (s->initiator_control & SC_PICO_SCSI_LINE_SEL) != 0 &&
                 s->initiator_drives_data &&
                 (s->initiator_data & (1u << s->target_id)) != 0;
  if(is_mine == false) {
    s->is_selection_seen = false;
    return false;
  }
  if(s->is_selection_seen == false) {
    s->is_selection_seen = true;
    s->selection_seen_ns = s->now_ns;
    return false;
  }
  if(s->now_ns - s->selection_seen_ns < TARGET_SELECT_NS) return false;
  if(has_odd_parity(s->initiator_data) == false) {
    note_violation(s, "selection IDs with bad parity");
  }
  s->target_lines = SC_PICO_SCSI_LINE_BSY;
  s->state = TARGET_SELECTED;
  return true;
}

static bool step_next_byte(sim* s) {
  if(s->segment_index == s->segment_count) {
    /* bus free */
    s->target_lines = 0;
    s->target_drives_data = false;
    s->state = TARGET_FREE;
    s->is_selection_seen = false;
    return true;
  }
  const segment* now = &s->segments[s->segment_index];
  uint32_t phase_lines = lines_of_phase(now->phase);
  if((s->target_lines & PHASE_LINES) != phase_lines) {
    s->target_lines = (s->target_lines & ~PHASE_LINES) | phase_lines;
    s->ready_ns = s->now_ns + TARGET_SETTLE_NS;
    return true;
  }
  if(s->now_ns < s->ready_ns) return false;
  if(is_in_phase(now->phase)) {
    s->target_data = with_parity(now->in[s->byte_index], s->sends_bad_parity);
    s->target_drives_data = true;
  }
  s->target_lines |= SC_PICO_SCSI_LINE_REQ;
  s->state = TARGET_WAIT_ACK;
  return true;
}

static bool step_ack(sim* s) {
  if((s->initiator_control & SC_PICO_SCSI_LINE_ACK) == 0) return false;
  const segment* now = &s->segments[s->segment_index];
  if(is_in_phase(now->phase) == false) {
    if(s->initiator_drives_data == false) {
      note_violation(s, "ACK in an out-phase without data");
    } else {
      if(has_odd_parity(s->initiator_data) == false) {
        note_violation(s, "initiator byte with bad parity");
      }
      now->out[s->byte_index] = (uint8_t)s->initiator_data;
    }
  }
  s->target_lines &= ~SC_PICO_SCSI_LINE_REQ;
  s->state = TARGET_WAIT_ACK_RELEASE;
  return true;
}

static bool step_ack_release(sim* s) {
  if((s->initiator_control & SC_PICO_SCSI_LINE_ACK) != 0) return false;
  s->target_drives_data = false;
  s->byte_index++;
  if(s->byte_index == s->segments[s->segment_index].length) {
    finish_segment(s);
    s->segment_index++;
    s->byte_index = 0;
  }
  s->state = TARGET_NEXT;
  return true;
}

static bool step_target(sim* s) {
  switch(s->state) {
    case TARGET_FREE:
      return step_selection(s);
    case TARGET_SELECTED:
      if((s->initiator_control & SC_PICO_SCSI_LINE_SEL) != 0) return false;
      /* a new command: first the opcode, the rest by its group */
      s->segment_count = 0;
      s->segment_index = 0;
      s->byte_index = 0;
      memset(s->cdb, 0, sizeof s->cdb);
      add_segment(s, PHASE_COMMAND, 1, NULL, s->cdb);
      s->ready_ns = s->now_ns;
      s->state = TARGET_NEXT;
      return true;
    case TARGET_NEXT:
      return step_next_byte(s);
    case TARGET_WAIT_ACK:
      return step_ack(s);
    case TARGET_WAIT_ACK_RELEASE:
      return step_ack_release(s);
  }
  return false;
}

static void settle(sim* s) {
  for(uint32_t step = 0; step < 32 && step_target(s); step++) {
  }
  if(s->initiator_drives_data && s->target_drives_data) {
    note_violation(s, "data bus contention");
  }
  bool is_io = (s->target_lines & SC_PICO_SCSI_LINE_IO) != 0;
  if(s->initiator_drives_data && is_io) {
    note_violation(s, "initiator drives data while I/O is asserted");
  }
}

/* ---- the bus ops -------------------------------------------------------- */

static uint32_t sim_read_lines(void* context) {
  sim* s = context;
  s->now_ns += NS_PER_READ;
  settle(s);
  uint32_t data = 0;
  if(s->initiator_drives_data) data |= s->initiator_data;
  if(s->target_drives_data) data |= s->target_data;
  return data | (s->target_lines & READABLE_TARGET_LINES);
}

static void sim_drive_data(void* context, uint32_t data_lines) {
  sim* s = context;
  if(s->initiator_drives_data == false || s->initiator_data != data_lines) {
    s->initiator_data_since_ns = s->now_ns;
  }
  s->initiator_drives_data = true;
  s->initiator_data = data_lines;
  settle(s);
}

static void sim_release_data(void* context) {
  sim* s = context;
  s->initiator_drives_data = false;
  settle(s);
}

static void sim_drive_control(void* context, uint32_t control_lines) {
  sim* s = context;
  uint32_t rising = control_lines & ~s->initiator_control;
  if((rising & SC_PICO_SCSI_LINE_SEL) != 0) {
    if((s->target_lines & SC_PICO_SCSI_LINE_BSY) != 0) {
      note_violation(s, "SEL while BSY is asserted");
    }
    /* which IDs were asked for: every data bit but ours */
    for(uint32_t id = 0; id < 7; id++) {
      if((s->initiator_data & (1u << id)) != 0) s->selections_at[id]++;
    }
  }
  if((rising & SC_PICO_SCSI_LINE_ACK) != 0) {
    if((s->target_lines & SC_PICO_SCSI_LINE_REQ) == 0) {
      note_violation(s, "ACK without REQ");
    }
    bool is_out = (s->target_lines & SC_PICO_SCSI_LINE_IO) == 0;
    bool is_set_up = s->initiator_drives_data &&
                     s->now_ns - s->initiator_data_since_ns >= ACK_SETUP_NS;
    if(is_out && is_set_up == false) {
      note_violation(s, "ACK before the data was set up");
    }
  }
  s->initiator_control = control_lines;
  settle(s);
}

static uint32_t sim_now_us(void* context) {
  sim* s = context;
  return (uint32_t)(s->now_ns / NS_PER_US);
}

static void sim_delay_ns(void* context, uint32_t delay_ns) {
  sim* s = context;
  s->now_ns += delay_ns;
  settle(s);
}

static void sim_idle(void* context) {
  sim* s = context;
  s->idle_calls++;
}

/* A fresh bus and scanner (in mode, at SCANNER_ID; id -1: none), the
 * initiator and io_scsi_pico started on it. */
static void start(scanner_mode mode, int32_t id) {
  memset(&g_sim, 0, sizeof g_sim);
  g_sim.target_id = id;
  g_sim.mode = mode;
  g_sim.failing_chunk = -1;
  /* the clock starts just below its 32-bit microsecond wrap, so the
   * probe and the upload run across it */
  g_sim.now_ns = (uint64_t)(UINT32_MAX - 500000u) * NS_PER_US;
  memset(&g_ops, 0, sizeof g_ops);
  g_ops.context = &g_sim;
  g_ops.read_lines = sim_read_lines;
  g_ops.drive_data = sim_drive_data;
  g_ops.release_data = sim_release_data;
  g_ops.drive_control = sim_drive_control;
  g_ops.now_us = sim_now_us;
  g_ops.delay_ns = sim_delay_ns;
  g_ops.idle = sim_idle;
  sc_pico_scsi_init(&g_ops);
  io_scsi_pico_start(&g_ops);
}

static bool is_bus_clean(void) {
  if(g_sim.violations != 0) {
    fprintf(stderr, "bus rule broken: %s\n", g_sim.first_violation);
  }
  return g_sim.violations == 0 &&
         g_sim.initiator_control == 0 &&
         g_sim.initiator_drives_data == false;
}

/* ---- what Sancho says --------------------------------------------------- */

static char said[16384];
static uint32_t said_length;

static void collect(sc_message_stream stream, const char* text) {
  (void)stream;
  uint32_t length = (uint32_t)strlen(text);
  if(said_length + length >= sizeof said) return;
  memcpy(said + said_length, text, length);
  said_length += length;
  said[said_length] = 0;
}

static void forget_said(void) {
  said_length = 0;
  said[0] = 0;
}

static uint8_t image[FT_UPLOAD_CHUNK_COUNT * FT_UPLOAD_CHUNK_BYTES];

static void make_image(void) {
  for(uint32_t i = 0; i < sizeof image; i++) {
    image[i] = (uint8_t)(((i * 7 + 3) ^ (i >> 8)) & 0xff);
  }
}

/* ---- the tests ---------------------------------------------------------- */

static void test_upload_to_loader(void) {
  start(SCANNER_LOADER, SCANNER_ID);
  forget_said();
  uint64_t started_ns = g_sim.now_ns;
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, collect);
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 1);
  CHECK(g_io_scanner == SCANNER_ID);
  /* every other ID asked once (the presence check), a loader keeps the
   * probe going; ours: the presence check and sc_connect's INQUIRY */
  for(uint32_t id = 0; id < 7; id++) {
    CHECK(g_sim.selections_at[id] == (id == SCANNER_ID ? 2u : 1u));
  }
  /* six empty IDs at 250 ms each, USB and Wi-Fi served between them */
  uint64_t probe_ms = (g_sim.now_ns - started_ns) / NS_PER_MS;
  CHECK(probe_ms >= 1500 && probe_ms < 1600);
  CHECK(g_sim.idle_calls >= 6);

  sc_upload_result result =
    sc_upload_microcode(image, sizeof image, collect, NULL);
  if(result != SC_UPLOAD_DONE) fprintf(stderr, "%s", said);
  CHECK(result == SC_UPLOAD_DONE);
  CHECK(is_bus_clean());
  CHECK(g_sim.mode == SCANNER_MICROCODE);
  CHECK(g_sim.page_reads == 1);
  CHECK(g_sim.trailers == 1);
  CHECK(g_sim.write_buffers == FT_UPLOAD_CHUNK_COUNT + 1);
  for(uint32_t chunk = 0; chunk < FT_UPLOAD_CHUNK_COUNT; chunk++) {
    CHECK(g_sim.chunk_writes[chunk] == 1);
    CHECK(memcmp(g_sim.memory[chunk], image + chunk * FT_UPLOAD_CHUNK_BYTES,
                 FT_UPLOAD_CHUNK_BYTES) == 0);
  }
  /* the commit's polls waited in io_sleep_ms, serving the idle op */
  CHECK(g_sim.polls == 4);
  CHECK(g_sim.idle_calls > 1000);
  CHECK(g_io_scanner == SCANNER_ID);
  uint8_t kept[SC_KEPT_INQUIRY_LENGTH];
  CHECK(sc_get_kept_inquiry(kept) >= 36);
  CHECK(memcmp(kept + 16, "FlexTight II    M333", 20) == 0);
  CHECK(strstr(said, "upload complete") != NULL);
  CHECK(strstr(said, "chunk 15 (to 3f00:0000): ok") != NULL);

  /* the next probe asks the ID that answered first, and stops there:
   * the microcode answers */
  memset(g_sim.selections_at, 0, sizeof g_sim.selections_at);
  found = sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, collect);
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 0);
  for(uint32_t id = 0; id < 7; id++) {
    CHECK(g_sim.selections_at[id] == (id == SCANNER_ID ? 2u : 0u));
  }
  /* and never uploads to it */
  uint32_t writes = g_sim.write_buffers;
  CHECK(sc_upload_microcode(image, sizeof image, collect, NULL) ==
        SC_UPLOAD_FAILED);
  CHECK(g_sim.write_buffers == writes);
  CHECK(is_bus_clean());
}

static void test_microcode_already_runs(void) {
  start(SCANNER_MICROCODE, SCANNER_ID);
  forget_said();
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, collect);
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 0);
  /* the microcode answering ends the probe: IDs 5 and 6 never asked */
  CHECK(g_sim.selections_at[5] == 0);
  CHECK(g_sim.selections_at[6] == 0);
  CHECK(sc_upload_microcode(image, sizeof image, collect, NULL) ==
        SC_UPLOAD_FAILED);
  CHECK(g_sim.write_buffers == 0);
  CHECK(g_sim.page_reads == 0);
  CHECK(strstr(said, "is not the loader") != NULL);
  CHECK(is_bus_clean());
}

static void test_no_scanner(void) {
  start(SCANNER_LOADER, -1);
  forget_said();
  uint64_t started_ns = g_sim.now_ns;
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, collect);
  CHECK(found.device_handle == IO_NO_SCANNER);
  CHECK(g_io_scanner == IO_NO_SCANNER);
  uint64_t probe_ms = (g_sim.now_ns - started_ns) / NS_PER_MS;
  CHECK(probe_ms >= 1750 && probe_ms < 1850);
  CHECK(g_sim.idle_calls == 7);
  CHECK(said_length == 0);
  /* a command to a missing ID, as ftio's callers see it */
  uint8_t answer[96];
  static const uint8_t inquiry[6] = {0x12, 0, 0, 0, 96, 0};
  int32_t response =
    io_send_command_to(2, inquiry, 6, IO_FROM_DEVICE, answer, 96, 3000);
  CHECK(response == IO_COMPLETED_WITH_ERROR);
  CHECK(strcmp(io_error_text(response), "ID 2: no target answered selection") ==
        0);
  CHECK(io_send_command_to(7, inquiry, 6, IO_FROM_DEVICE, answer, 96, 3000) ==
        IO_REJECTED);
  CHECK(io_send_command_to(IO_NO_SCANNER, inquiry, 6, IO_FROM_DEVICE, answer,
                           96, 3000) == IO_REJECTED);
  CHECK(is_bus_clean());
}

static void test_chunk_fails(void) {
  start(SCANNER_LOADER, SCANNER_ID);
  g_sim.failing_chunk = 3;
  forget_said();
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, collect);
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(sc_upload_microcode(image, sizeof image, collect, NULL) ==
        SC_UPLOAD_FAILED);
  /* chunks 0-2 went in, 3 failed (autosense asked once), nothing after,
   * never the trailer */
  CHECK(g_sim.write_buffers == 4);
  CHECK(g_sim.chunk_writes[2] == 1);
  CHECK(g_sim.chunk_writes[3] == 0);
  CHECK(g_sim.trailers == 0);
  CHECK(g_sim.mode == SCANNER_LOADER);
  CHECK(g_sim.sense_requests == 1);
  CHECK(strstr(said,
               "chunk  3 (to 3300:0000): ID 4: I/O completed with "
               "error status=02 sense key=5 asc=24 ascq=00") != NULL);
  CHECK(strstr(said, "upload aborted; power-cycle and retry") != NULL);
  CHECK(is_bus_clean());
}

static void test_scanner_without_parity(void) {
  start(SCANNER_LOADER, SCANNER_ID);
  g_sim.sends_bad_parity = true;
  forget_said();
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, collect);
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 1);
  CHECK(strstr(said,
               "SCSI ID 4 answers with bad parity: parity checks off "
               "for it\n") != NULL);
  CHECK(sc_upload_microcode(image, sizeof image, collect, NULL) ==
        SC_UPLOAD_DONE);
  CHECK(g_sim.trailers == 1);
  /* said once: the next probe knows */
  forget_said();
  found = sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, collect);
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(said_length == 0);
  CHECK(is_bus_clean());
}

static void test_clock_and_sleep(void) {
  start(SCANNER_LOADER, -1);
  /* across the bus clock's wrap (500 ms after the start) */
  uint32_t before_ms = io_now_ms();
  uint64_t before_ns = g_sim.now_ns;
  io_sleep_ms(1500);
  uint32_t slept_ms = io_now_ms() - before_ms;
  CHECK(slept_ms >= 1500 && slept_ms <= 1501);
  CHECK((g_sim.now_ns - before_ns) / NS_PER_MS >= 1500);
  /* the idle op between 100 us steps */
  CHECK(g_sim.idle_calls >= 15000);
}

int main(void) {
  make_image();
  test_upload_to_loader();
  test_microcode_already_runs();
  test_no_scanner();
  test_chunk_fails();
  test_scanner_without_parity();
  test_clock_and_sleep();
  printf("test_upload: %d checks ok\n", ft_checks);
  return 0;
}
