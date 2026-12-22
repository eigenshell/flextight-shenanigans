/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_upload.h"
#include "io_scsi.h"
#include "io_scsi_pico.h"
#include "sancho.h"
#include "sc_microcode_upload.h"
#include "sc_pico_scsi.h"
#include "test/ftest.h"

void sc_run_reset_session(void) {}

uint8_t* sc_borrow_line_or_null(uint16_t bytes) {
  (void)bytes;
  return NULL;
}

void sc_give_back_line(void) {}

#define SIMULATED_NS_PER_READ 1000u
#define NS_PER_US 1000u
#define NS_PER_MS 1000000ull
#define TARGET_SELECTION_RESPONSE_NS 3000u
#define TARGET_PHASE_SETTLE_NS 400u
#define SCSI_DESKEW_DELAY_NS 45u
#define SCSI_CABLE_SKEW_DELAY_NS 10u
#define DATA_SETUP_BEFORE_ACK_NS \
  (SCSI_DESKEW_DELAY_NS + SCSI_CABLE_SKEW_DELAY_NS)
#define CLOCK_START_US_BEFORE_WRAP 500000u
#define SCANNER_ID 4
#define NO_TARGET (-1)
#define NO_FAILING_CHUNK (-1)
#define SEGMENTS_MAX 6
#define PACKET_HEADER_BYTES 10
#define PACKET_RUN 0x00
#define PACKET_WRITE_MEMORY 0x01
#define FIRST_CHUNK_SEGMENT_HIGH_BYTE 0x30u
#define SENSE_KEY_ILLEGAL_REQUEST 0x05
#define ASC_INVALID_FIELD_IN_CDB 0x24
#define PHASE_LINES \
  (SC_PICO_SCSI_LINE_MSG | SC_PICO_SCSI_LINE_CD | SC_PICO_SCSI_LINE_IO)
#define DESKTOP_BOARD_READABLE_TARGET_LINES \
  (SC_PICO_SCSI_LINE_BSY |                  \
   SC_PICO_SCSI_LINE_REQ |                  \
   SC_PICO_SCSI_LINE_MSG |                  \
   SC_PICO_SCSI_LINE_CD |                   \
   SC_PICO_SCSI_LINE_IO)

typedef enum {
  PHASE_DATA_OUT = 0,
  PHASE_DATA_IN = 1,
  PHASE_COMMAND = 2,
  PHASE_STATUS = 3,
  PHASE_MESSAGE_IN = 7
} bus_phase;

typedef struct segment {
  bus_phase phase;
  uint32_t length;
  const uint8_t* sent_by_target;
  uint8_t* received_by_target;
} segment;

typedef enum {
  TARGET_FREE,
  TARGET_SELECTED_WAIT_SEL_RELEASE,
  TARGET_NEXT_BYTE,
  TARGET_WAIT_ACK,
  TARGET_WAIT_ACK_RELEASE
} target_state;

typedef enum {
  SCANNER_LOADER,
  SCANNER_COMMITTING_AFTER_THE_TRAILER,
  SCANNER_MICROCODE
} scanner_mode;

typedef struct sim {
  uint64_t now_ns;
  bool initiator_drives_data;
  uint32_t initiator_data;
  uint64_t initiator_data_since_ns;
  uint32_t initiator_control;
  uint32_t target_lines;
  bool target_drives_data;
  uint32_t target_data;
  int32_t target_id;
  target_state state;
  bool is_selection_seen;
  uint64_t selection_seen_ns;
  uint64_t target_idle_until_ns;
  segment segments[SEGMENTS_MAX];
  uint32_t segment_count;
  uint32_t segment_index;
  uint32_t byte_index;
  uint8_t cdb[16];
  uint8_t status;
  uint8_t status_reserved_bits;
  uint8_t message;
  uint8_t data_in[96];
  uint8_t data_out[FT_UPLOAD_CHUNK_BYTES + PACKET_HEADER_BYTES];
  scanner_mode mode;
  bool sends_bad_parity;
  uint32_t commit_polls_left;
  int32_t failing_chunk;
  uint8_t loader_memory[FT_UPLOAD_CHUNK_COUNT][FT_UPLOAD_CHUNK_BYTES];
  uint32_t chunk_writes[FT_UPLOAD_CHUNK_COUNT];
  uint32_t selections_at[8];
  uint32_t inquiries;
  uint32_t page_reads;
  uint32_t write_buffers;
  uint32_t trailers;
  uint32_t polls;
  uint32_t sense_requests;
  uint32_t idle_calls;
  uint32_t violations;
  char first_violation_text[160];
} sim;

static sim g_sim;
static sc_pico_scsi_bus_ops g_ops;

static void note_violation(sim* s, const char* what) {
  if(s->violations == 0) {
    snprintf(s->first_violation_text, sizeof s->first_violation_text,
             "%s (at %llu ns)", what, (unsigned long long)s->now_ns);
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
                        const uint8_t* sent_by_target,
                        uint8_t* received_by_target) {
  CHECK(s->segment_count < SEGMENTS_MAX);
  segment* added = &s->segments[s->segment_count];
  s->segment_count++;
  added->phase = phase;
  added->length = length;
  added->sent_by_target = sent_by_target;
  added->received_by_target = received_by_target;
}

#define SCANNER_POLL_OPCODE 0xdf
#define SCANNER_STOP_OPCODE 0xdb

static uint32_t get_cdb_length_by_opcode_group(uint8_t opcode) {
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

static uint32_t get_buffer_command_transfer_length(const uint8_t* cdb) {
  return ((uint32_t)cdb[6] << 16) | ((uint32_t)cdb[7] << 8) | cdb[8];
}

static void add_status_and_command_complete(sim* s, uint8_t status) {
  s->status = status | s->status_reserved_bits;
  s->message = 0x00;
  add_segment(s, PHASE_STATUS, 1, &s->status, NULL);
  add_segment(s, PHASE_MESSAGE_IN, 1, &s->message, NULL);
}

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
      add_status_and_command_complete(s, 0x00);
      return;
    }
    case 0x03: {
      s->sense_requests++;
      static const uint8_t sense[18] = {
        0x70, 0, SENSE_KEY_ILLEGAL_REQUEST, 0, 0, 0, 0, 0x0a, 0, 0,
        0,    0, ASC_INVALID_FIELD_IN_CDB,  0, 0, 0, 0, 0};
      memcpy(s->data_in, sense, sizeof sense);
      uint32_t length = cdb[4] < sizeof sense ? cdb[4] : sizeof sense;
      add_segment(s, PHASE_DATA_IN, length, s->data_in, NULL);
      add_status_and_command_complete(s, 0x00);
      return;
    }
    case 0x3c: {
      s->page_reads++;
      uint32_t length = get_buffer_command_transfer_length(cdb);
      CHECK(length <= sizeof s->data_in);
      for(uint32_t i = 0; i < length; i++) s->data_in[i] = (uint8_t)i;
      add_segment(s, PHASE_DATA_IN, length, s->data_in, NULL);
      add_status_and_command_complete(s, 0x00);
      return;
    }
    case 0x3b: {
      s->write_buffers++;
      if(s->mode != SCANNER_LOADER) {
        note_violation(s, "WRITE BUFFER to a scanner not in its loader");
      }
      uint32_t length = get_buffer_command_transfer_length(cdb);
      CHECK(length <= sizeof s->data_out);
      add_segment(s, PHASE_DATA_OUT, length, NULL, s->data_out);
      add_status_and_command_complete(s, 0x00);
      return;
    }
    case 0xdf: {
      s->polls++;
      if(s->mode == SCANNER_COMMITTING_AFTER_THE_TRAILER) {
        if(s->commit_polls_left > 0) {
          s->commit_polls_left--;
          s->data_in[0] = 0x38;
          s->data_in[1] = 0xc9;
        } else {
          s->mode = SCANNER_MICROCODE;
        }
      }
      uint32_t length = cdb[4] < 2 ? cdb[4] : 2;
      add_segment(s, PHASE_DATA_IN, length, s->data_in, NULL);
      add_status_and_command_complete(s, 0x00);
      return;
    }
    default:
      add_status_and_command_complete(s, 0x02);
      return;
  }
}

static void take_write_buffer_data(sim* s, uint32_t length) {
  const uint8_t* packet = s->data_out;
  if(packet[0] == PACKET_WRITE_MEMORY &&
     length == FT_UPLOAD_CHUNK_BYTES + PACKET_HEADER_BYTES) {
    uint32_t chunk = (uint32_t)packet[1] - FIRST_CHUNK_SEGMENT_HIGH_BYTE;
    CHECK(chunk < FT_UPLOAD_CHUNK_COUNT);
    if(s->failing_chunk != NO_FAILING_CHUNK &&
       chunk == (uint32_t)s->failing_chunk) {
      s->status = 0x02;
      return;
    }
    memcpy(s->loader_memory[chunk], packet + PACKET_HEADER_BYTES,
           FT_UPLOAD_CHUNK_BYTES);
    s->chunk_writes[chunk]++;
    return;
  }
  if(packet[0] == PACKET_RUN && length == PACKET_HEADER_BYTES) {
    static const uint8_t run_from_3001_000e[PACKET_HEADER_BYTES] = {
      PACKET_RUN, 0x30, 0x01, 0x00, 0x0e, 0, 0, 0, 0, 0};
    CHECK(memcmp(packet, run_from_3001_000e, sizeof run_from_3001_000e) == 0);
    s->trailers++;
    s->mode = SCANNER_COMMITTING_AFTER_THE_TRAILER;
    s->commit_polls_left = 3;
    return;
  }
  s->status = 0x02;
}

static void add_next_segment_of_the_command(sim* s) {
  const segment* done = &s->segments[s->segment_index];
  if(done->phase == PHASE_COMMAND && s->segment_index == 0) {
    uint32_t length = get_cdb_length_by_opcode_group(s->cdb[0]);
    add_segment(s, PHASE_COMMAND, length - 1, NULL, s->cdb + 1);
    return;
  }
  if(done->phase == PHASE_COMMAND) {
    answer_command(s);
    return;
  }
  if(done->phase == PHASE_DATA_OUT) take_write_buffer_data(s, done->length);
}

static bool step_selection(sim* s) {
  if(s->target_id == NO_TARGET) return false;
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
  if(s->now_ns - s->selection_seen_ns < TARGET_SELECTION_RESPONSE_NS) {
    return false;
  }
  if(has_odd_parity(s->initiator_data) == false) {
    note_violation(s, "selection IDs with bad parity");
  }
  s->target_lines = SC_PICO_SCSI_LINE_BSY;
  s->state = TARGET_SELECTED_WAIT_SEL_RELEASE;
  return true;
}

static void go_bus_free(sim* s) {
  s->target_lines = 0;
  s->target_drives_data = false;
  s->state = TARGET_FREE;
  s->is_selection_seen = false;
}

static bool step_next_byte(sim* s) {
  if(s->segment_index == s->segment_count) {
    go_bus_free(s);
    return true;
  }
  const segment* now = &s->segments[s->segment_index];
  uint32_t phase_lines = lines_of_phase(now->phase);
  if((s->target_lines & PHASE_LINES) != phase_lines) {
    s->target_lines = (s->target_lines & ~PHASE_LINES) | phase_lines;
    s->target_idle_until_ns = s->now_ns + TARGET_PHASE_SETTLE_NS;
    return true;
  }
  if(s->now_ns < s->target_idle_until_ns) return false;
  if(is_in_phase(now->phase)) {
    s->target_data =
      with_parity(now->sent_by_target[s->byte_index], s->sends_bad_parity);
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
      now->received_by_target[s->byte_index] = (uint8_t)s->initiator_data;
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
    add_next_segment_of_the_command(s);
    s->segment_index++;
    s->byte_index = 0;
  }
  s->state = TARGET_NEXT_BYTE;
  return true;
}

static void start_command_with_its_opcode(sim* s) {
  s->segment_count = 0;
  s->segment_index = 0;
  s->byte_index = 0;
  memset(s->cdb, 0, sizeof s->cdb);
  add_segment(s, PHASE_COMMAND, 1, NULL, s->cdb);
  s->target_idle_until_ns = s->now_ns;
  s->state = TARGET_NEXT_BYTE;
}

static bool step_target_has_changed(sim* s) {
  switch(s->state) {
    case TARGET_FREE:
      return step_selection(s);
    case TARGET_SELECTED_WAIT_SEL_RELEASE:
      if((s->initiator_control & SC_PICO_SCSI_LINE_SEL) != 0) return false;
      start_command_with_its_opcode(s);
      return true;
    case TARGET_NEXT_BYTE:
      return step_next_byte(s);
    case TARGET_WAIT_ACK:
      return step_ack(s);
    case TARGET_WAIT_ACK_RELEASE:
      return step_ack_release(s);
  }
  return false;
}

static void let_target_react_and_check_rules(sim* s) {
  for(uint32_t step = 0; step < 32 && step_target_has_changed(s); step++) {
  }
  if(s->initiator_drives_data && s->target_drives_data) {
    note_violation(s, "data bus contention");
  }
  bool is_io = (s->target_lines & SC_PICO_SCSI_LINE_IO) != 0;
  if(s->initiator_drives_data && is_io) {
    note_violation(s, "initiator drives data while I/O is asserted");
  }
}

static uint32_t sim_read_asserted_lines(void* context) {
  sim* s = context;
  s->now_ns += SIMULATED_NS_PER_READ;
  let_target_react_and_check_rules(s);
  uint32_t data = 0;
  if(s->initiator_drives_data) data |= s->initiator_data;
  if(s->target_drives_data) data |= s->target_data;
  return data | (s->target_lines & DESKTOP_BOARD_READABLE_TARGET_LINES);
}

static void sim_drive_data(void* context, uint32_t data_lines) {
  sim* s = context;
  if(s->initiator_drives_data == false || s->initiator_data != data_lines) {
    s->initiator_data_since_ns = s->now_ns;
  }
  s->initiator_drives_data = true;
  s->initiator_data = data_lines;
  let_target_react_and_check_rules(s);
}

static void sim_release_data(void* context) {
  sim* s = context;
  s->initiator_drives_data = false;
  let_target_react_and_check_rules(s);
}

static void count_selected_target_ids(sim* s) {
  for(uint32_t id = 0; id < SC_PICO_SCSI_OWN_ID; id++) {
    if((s->initiator_data & (1u << id)) != 0) s->selections_at[id]++;
  }
}

static void sim_drive_control(void* context, uint32_t control_lines) {
  sim* s = context;
  uint32_t rising = control_lines & ~s->initiator_control;
  if((rising & SC_PICO_SCSI_LINE_SEL) != 0) {
    if((s->target_lines & SC_PICO_SCSI_LINE_BSY) != 0) {
      note_violation(s, "SEL while BSY is asserted");
    }
    count_selected_target_ids(s);
  }
  if((rising & SC_PICO_SCSI_LINE_ACK) != 0) {
    if((s->target_lines & SC_PICO_SCSI_LINE_REQ) == 0) {
      note_violation(s, "ACK without REQ");
    }
    bool is_out = (s->target_lines & SC_PICO_SCSI_LINE_IO) == 0;
    bool is_set_up =
      s->initiator_drives_data &&
      s->now_ns - s->initiator_data_since_ns >= DATA_SETUP_BEFORE_ACK_NS;
    if(is_out && is_set_up == false) {
      note_violation(s, "ACK before the data was set up");
    }
  }
  s->initiator_control = control_lines;
  let_target_react_and_check_rules(s);
}

static uint32_t sim_now_us(void* context) {
  sim* s = context;
  return (uint32_t)(s->now_ns / NS_PER_US);
}

static void sim_delay_ns(void* context, uint32_t delay_ns) {
  sim* s = context;
  s->now_ns += delay_ns;
  let_target_react_and_check_rules(s);
}

static void sim_idle(void* context) {
  sim* s = context;
  s->idle_calls++;
}

static uint64_t ns_just_before_the_clock_wrap(void) {
  return (uint64_t)(UINT32_MAX - CLOCK_START_US_BEFORE_WRAP) * NS_PER_US;
}

static void start_bus_with_scanner(scanner_mode mode, int32_t target_id) {
  memset(&g_sim, 0, sizeof g_sim);
  g_sim.target_id = target_id;
  g_sim.mode = mode;
  g_sim.failing_chunk = NO_FAILING_CHUNK;
  g_sim.now_ns = ns_just_before_the_clock_wrap();
  memset(&g_ops, 0, sizeof g_ops);
  g_ops.context = &g_sim;
  g_ops.read_asserted_lines = sim_read_asserted_lines;
  g_ops.drive_data = sim_drive_data;
  g_ops.release_data = sim_release_data;
  g_ops.drive_control = sim_drive_control;
  g_ops.now_us = sim_now_us;
  g_ops.delay_ns = sim_delay_ns;
  g_ops.idle_that_never_touches_the_bus = sim_idle;
  sc_pico_scsi_init(&g_ops);
  io_scsi_pico_start(&g_ops);
}

static bool is_bus_clean(void) {
  if(g_sim.violations != 0) {
    fprintf(stderr, "bus rule broken: %s\n", g_sim.first_violation_text);
  }
  return g_sim.violations == 0 &&
         g_sim.initiator_control == 0 &&
         g_sim.initiator_drives_data == false;
}

static char said[16384];
static uint32_t said_length;

static void collect(void* context, sc_message_stream stream, const char* text) {
  (void)context;
  (void)stream;
  uint32_t length = (uint32_t)strlen(text);
  if(said_length + length >= sizeof said) return;
  memcpy(said + said_length, text, length);
  said_length += length;
  said[said_length] = 0;
}

static const sc_message_target COLLECT = {collect, NULL};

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

static uint8_t g_packet[SC_UPLOAD_PACKET_BYTES];
static io_scanner_handle g_scanner = IO_NO_SCANNER;

static scanner_info probe(void) {
  scanner_info found =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, &COLLECT);
  g_scanner = found.device_handle;
  return found;
}

static scanner_info start_loader_and_probe(void) {
  start_bus_with_scanner(SCANNER_LOADER, SCANNER_ID);
  forget_said();
  return probe();
}

static void start_loader_probe_and_upload(void) {
  start_loader_and_probe();
  sc_upload_result result = sc_upload_microcode(&g_scanner, image, sizeof image,
                                                g_packet, &COLLECT, NULL);
  if(result != SC_UPLOAD_DONE) fprintf(stderr, "%s", said);
  CHECK(result == SC_UPLOAD_DONE);
}

static void test_probe_asks_every_id_once_and_the_loader_twice(void) {
  scanner_info found = start_loader_and_probe();
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 1);
  CHECK(g_scanner == SCANNER_ID);
  for(uint32_t id = 0; id < SC_PICO_SCSI_OWN_ID; id++) {
    CHECK(g_sim.selections_at[id] == (id == SCANNER_ID ? 2u : 1u));
  }
}

static void test_six_silent_ids_cost_250_ms_each_serving_idle_between(void) {
  start_bus_with_scanner(SCANNER_LOADER, SCANNER_ID);
  forget_said();
  uint64_t started_ns = g_sim.now_ns;
  probe();
  uint64_t probe_ms = (g_sim.now_ns - started_ns) / NS_PER_MS;
  CHECK(probe_ms >= 1500 && probe_ms < 1600);
  CHECK(g_sim.idle_calls >= 6);
}

static void test_upload_to_loader(void) {
  start_loader_probe_and_upload();
  CHECK(is_bus_clean());
  CHECK(g_sim.mode == SCANNER_MICROCODE);
  CHECK(g_sim.page_reads == 1);
  CHECK(g_sim.trailers == 1);
  CHECK(g_sim.write_buffers == FT_UPLOAD_CHUNK_COUNT + 1);
  for(uint32_t chunk = 0; chunk < FT_UPLOAD_CHUNK_COUNT; chunk++) {
    CHECK(g_sim.chunk_writes[chunk] == 1);
    CHECK(memcmp(g_sim.loader_memory[chunk],
                 image + chunk * FT_UPLOAD_CHUNK_BYTES,
                 FT_UPLOAD_CHUNK_BYTES) == 0);
  }
  CHECK(g_scanner == SCANNER_ID);
  uint8_t kept[SC_KEPT_INQUIRY_LENGTH];
  CHECK(sc_copy_kept_inquiry(kept) >= 36);
  CHECK(memcmp(kept + 16, "FlexTight II    M333", 20) == 0);
  CHECK(strstr(said, "upload complete") != NULL);
  CHECK(strstr(said, "chunk 15 (to 3f00:0000): ok") != NULL);
}

static void test_upload_commit_polls_wait_in_io_sleep_serving_idle(void) {
  start_loader_probe_and_upload();
  CHECK(g_sim.polls == 4);
  CHECK(g_sim.idle_calls > 1000);
}

static void test_next_probe_asks_the_answering_id_first_and_stops_there(void) {
  start_loader_probe_and_upload();
  memset(g_sim.selections_at, 0, sizeof g_sim.selections_at);
  scanner_info found = probe();
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 0);
  for(uint32_t id = 0; id < SC_PICO_SCSI_OWN_ID; id++) {
    CHECK(g_sim.selections_at[id] == (id == SCANNER_ID ? 2u : 0u));
  }
  CHECK(is_bus_clean());
}

static void test_uploaded_microcode_never_gets_a_second_upload(void) {
  start_loader_probe_and_upload();
  probe();
  uint32_t writes = g_sim.write_buffers;
  CHECK(sc_upload_microcode(&g_scanner, image, sizeof image, g_packet, &COLLECT,
                            NULL) == SC_UPLOAD_FAILED);
  CHECK(g_sim.write_buffers == writes);
  CHECK(is_bus_clean());
}

static void test_running_microcode_ends_the_probe_before_ids_5_and_6(void) {
  start_bus_with_scanner(SCANNER_MICROCODE, SCANNER_ID);
  forget_said();
  scanner_info found = probe();
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 0);
  CHECK(g_sim.selections_at[5] == 0);
  CHECK(g_sim.selections_at[6] == 0);
  CHECK(sc_upload_microcode(&g_scanner, image, sizeof image, g_packet, &COLLECT,
                            NULL) == SC_UPLOAD_FAILED);
  CHECK(g_sim.write_buffers == 0);
  CHECK(g_sim.page_reads == 0);
  CHECK(strstr(said, "is not the loader") != NULL);
  CHECK(is_bus_clean());
}

static void test_no_scanner(void) {
  start_bus_with_scanner(SCANNER_LOADER, NO_TARGET);
  forget_said();
  uint64_t started_ns = g_sim.now_ns;
  scanner_info found = probe();
  CHECK(found.device_handle == IO_NO_SCANNER);
  CHECK(g_scanner == IO_NO_SCANNER);
  uint64_t probe_ms = (g_sim.now_ns - started_ns) / NS_PER_MS;
  CHECK(probe_ms >= 1750 && probe_ms < 1850);
  CHECK(g_sim.idle_calls == 7);
  CHECK(said_length == 0);
  CHECK(is_bus_clean());
}

static void test_command_to_a_missing_id_reports_no_selection(void) {
  start_bus_with_scanner(SCANNER_LOADER, NO_TARGET);
  uint8_t answer[96];
  static const uint8_t inquiry[6] = {0x12, 0, 0, 0, 96, 0};
  int32_t response =
    io_send_command(2, inquiry, 6, IO_FROM_DEVICE, answer, 96, 3000);
  CHECK(response == IO_COMPLETED_WITH_ERROR_STATUS);
  CHECK(strcmp(io_describe_last_failure(response),
               "ID 2: no target answered selection") == 0);
  CHECK(io_send_command(7, inquiry, 6, IO_FROM_DEVICE, answer, 96, 3000) ==
        IO_REJECTED_BY_OS);
  CHECK(io_send_command(IO_NO_SCANNER, inquiry, 6, IO_FROM_DEVICE, answer, 96,
                        3000) == IO_REJECTED_BY_OS);
  CHECK(is_bus_clean());
}

static void test_failed_chunk_stops_the_upload_before_the_trailer(void) {
  start_bus_with_scanner(SCANNER_LOADER, SCANNER_ID);
  g_sim.failing_chunk = 3;
  forget_said();
  scanner_info found = probe();
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(sc_upload_microcode(&g_scanner, image, sizeof image, g_packet, &COLLECT,
                            NULL) == SC_UPLOAD_FAILED);
  uint32_t chunks_0_to_2_and_the_failing_3 = 4;
  CHECK(g_sim.write_buffers == chunks_0_to_2_and_the_failing_3);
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

static void test_scanner_without_parity_gets_parity_off_said_once(void) {
  start_bus_with_scanner(SCANNER_LOADER, SCANNER_ID);
  g_sim.sends_bad_parity = true;
  forget_said();
  scanner_info found = probe();
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 1);
  CHECK(strstr(said,
               "SCSI ID 4 answers with bad parity: parity checks off "
               "for it\n") != NULL);
  CHECK(sc_upload_microcode(&g_scanner, image, sizeof image, g_packet, &COLLECT,
                            NULL) == SC_UPLOAD_DONE);
  CHECK(g_sim.trailers == 1);
  forget_said();
  found = probe();
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(said_length == 0);
  CHECK(is_bus_clean());
}

static void test_reserved_status_bits_still_read_as_good(void) {
  start_bus_with_scanner(SCANNER_LOADER, SCANNER_ID);
  g_sim.status_reserved_bits = 0xc1;
  forget_said();
  scanner_info found = probe();
  CHECK(found.device_handle == SCANNER_ID);
  CHECK(found.is_loader == 1);
  CHECK(sc_upload_microcode(&g_scanner, image, sizeof image, g_packet, &COLLECT,
                            NULL) == SC_UPLOAD_DONE);
  CHECK(g_sim.sense_requests == 0);
  CHECK(is_bus_clean());
}

static void test_scanner_poll_and_stop_in_groups_6_and_7_are_6_byte_cdbs(void) {
  CHECK(SCANNER_POLL_OPCODE >> 5 == 6);
  CHECK(SCANNER_STOP_OPCODE >> 5 == 6);
  CHECK(get_cdb_length_by_opcode_group(SCANNER_POLL_OPCODE) == 6);
  CHECK(get_cdb_length_by_opcode_group(SCANNER_STOP_OPCODE) == 6);
  CHECK(get_cdb_length_by_opcode_group(0xe0) == 6);
}

static void test_sleep_across_the_clock_wrap_calls_idle_every_100_us(void) {
  start_bus_with_scanner(SCANNER_LOADER, NO_TARGET);
  uint32_t before_ms = io_monotonic_ms();
  uint64_t before_ns = g_sim.now_ns;
  io_sleep_ms(1500);
  uint32_t slept_ms = io_monotonic_ms() - before_ms;
  CHECK(slept_ms >= 1500 && slept_ms <= 1501);
  CHECK((g_sim.now_ns - before_ns) / NS_PER_MS >= 1500);
  uint32_t idle_calls_at_one_per_100_us = 15000;
  CHECK(g_sim.idle_calls >= idle_calls_at_one_per_100_us);
}

static void orphan_a_transfer(bus_phase phase, uint32_t length,
                              uint32_t at_byte) {
  start_bus_with_scanner(SCANNER_LOADER, SCANNER_ID);
  char older[2048];
  io_scsi_pico_take_a_new_wedge_text(older, sizeof older);
  g_sim.segment_count = 0;
  g_sim.segment_index = 0;
  g_sim.byte_index = at_byte;
  add_segment(&g_sim, phase, length, g_sim.data_in, g_sim.data_out);
  add_status_and_command_complete(&g_sim, 0x00);
  g_sim.target_lines = SC_PICO_SCSI_LINE_BSY;
  g_sim.target_idle_until_ns = g_sim.now_ns;
  g_sim.state = TARGET_NEXT_BYTE;
}

static const uint8_t INQUIRY_OF_96[6] = {0x12, 0, 0, 0, 96, 0};

static void test_an_orphaned_inquiry_is_drained_and_its_record_kept(void) {
  orphan_a_transfer(PHASE_DATA_IN, 96, 40);
  uint8_t answer[96];
  int32_t loaders_inquiry_bytes = 36;
  CHECK(io_send_command(SCANNER_ID, INQUIRY_OF_96, 6, IO_FROM_DEVICE, answer,
                        96, 3000) == loaders_inquiry_bytes);
  CHECK(g_sim.inquiries == 1);
  char text[2048];
  CHECK(io_scsi_pico_take_a_new_wedge_text(text, sizeof text));
  CHECK(strstr(text,
               " ms drained an orphaned transfer: 58 bytes, status 00, "
               "phases data-in status message-in, first bytes") != NULL);
  CHECK(io_scsi_pico_take_a_new_wedge_text(text, sizeof text) == false);
  CHECK(is_bus_clean());
}

static void test_a_scanner_stuck_waiting_for_data_is_told_and_gets_none(void) {
  orphan_a_transfer(PHASE_DATA_OUT, FT_UPLOAD_CHUNK_BYTES, 100);
  uint8_t answer[96];
  int32_t response = io_send_command(SCANNER_ID, INQUIRY_OF_96, 6,
                                     IO_FROM_DEVICE, answer, 96, 3000);
  CHECK(response == IO_TIMED_OUT);
  CHECK(strcmp(io_describe_last_failure(response),
               "ID 4: the scanner is stuck waiting for data: power-cycle it") ==
        0);
  CHECK(g_sim.selections_at[SCANNER_ID] == 0);
  CHECK(g_sim.byte_index == 100);
  char text[2048];
  CHECK(io_scsi_pico_take_a_new_wedge_text(text, sizeof text));
  CHECK(strstr(text,
               "phases data-out, first bytes; the scanner is stuck waiting "
               "for data, sent none: power-cycle it") != NULL);
  CHECK(is_bus_clean());
}

int main(void) {
  make_image();
  test_an_orphaned_inquiry_is_drained_and_its_record_kept();
  test_a_scanner_stuck_waiting_for_data_is_told_and_gets_none();
  test_probe_asks_every_id_once_and_the_loader_twice();
  test_six_silent_ids_cost_250_ms_each_serving_idle_between();
  test_upload_to_loader();
  test_upload_commit_polls_wait_in_io_sleep_serving_idle();
  test_next_probe_asks_the_answering_id_first_and_stops_there();
  test_uploaded_microcode_never_gets_a_second_upload();
  test_running_microcode_ends_the_probe_before_ids_5_and_6();
  test_no_scanner();
  test_command_to_a_missing_id_reports_no_selection();
  test_failed_chunk_stops_the_upload_before_the_trailer();
  test_scanner_without_parity_gets_parity_off_said_once();
  test_reserved_status_bits_still_read_as_good();
  test_scanner_poll_and_stop_in_groups_6_and_7_are_6_byte_cdbs();
  test_sleep_across_the_clock_wrap_calls_idle_every_100_us();
  printf("test_upload: %d checks ok\n", ft_checks);
  return 0;
}
