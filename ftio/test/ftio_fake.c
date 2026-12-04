/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_host.h"
#include "io_scsi.h"

static const char* g_only_device_path_or_null;
static uint32_t g_virtual_now_ms;
static int g_next_poll_is_busy;
static long g_full_lines_sent;
static int g_upload_trailer_arrived;
static uint8_t* g_image_or_null;
static long g_image_size_bytes;
static int g_image_was_looked_for;
static int g_floods_since_set_window;
static long g_image_lines_since_set_window;
static long g_holder_lead_lines;
#define FAKE_STATE_IDLE 8
#define FAKE_STATE_SEEK 32
#define FAKE_STATE_SCANNING 36
#define FAKE_SEEK_MS 1500
#define STALE_BYTE 0xee
#define LEAD_BYTE 0xdd
static int g_state = FAKE_STATE_IDLE;
#define FAKE_MAIN_LOOP_RUNS_A_WRITE_AFTER_MS 5
#define DATA_SEGMENT_BYTES 0x10000
#define DATA_SEGMENT 0x4000
#define WRITE_PACKET_MAX_BYTES 0x110
#define WRITE_PACKET_SEGMENT_OFFSET 1
#define WRITE_PACKET_ADDRESS_OFFSET 3
#define WRITE_PACKET_FLAGS_OFFSET 9
#define WRITE_PACKET_FLAGS_MEMORY 0x00
#define POLL_PENDING_7639_HIGH_BYTE 0x08
static uint8_t g_data_segment[DATA_SEGMENT_BYTES];
static uint8_t g_pending_write_packet[WRITE_PACKET_MAX_BYTES];
static uint32_t g_pending_write_bytes;
static uint32_t g_pending_write_since_ms;
static int g_is_write_pending;
static int g_is_7639_left_set_by_a_lost_write;
static int g_last_scan_has_no_calibration;
static uint32_t g_set_window_at_ms;
static long g_lead_lines_to_send;

static int scan_state_now_seeking_first_when_uncalibrated(void) {
  if(g_state == FAKE_STATE_SCANNING &&
     g_last_scan_has_no_calibration &&
     g_virtual_now_ms - g_set_window_at_ms < FAKE_SEEK_MS)
    return FAKE_STATE_SEEK;
  return g_state;
}

#define DRUM_STEPS_BELOW_WHICH_SCANS_START_AT_HOLDER_LOADING_END 24500L
#define LEAD_LINES 658L
#define LEAD_DRUM_STEPS 12000L
#define CODE_FIRST_LINE 38L
#define CODE_END_LINE 122L
#define CODE_CENTRE_PER_666 313.0
#define CODE_CELL_PIXELS_AT_525_PPI 16.25
#define CODE_CELLS 33

#define WRITE_BUFFER_OPCODE 0x3b
#define READ_BUFFER_OPCODE 0x3c
#define INQUIRY_OPCODE 0x12
#define SCANNER_READY_OPCODE 0xdf
#define SET_WINDOW_OPCODE 0x24
#define PACKET_HEADER_BYTES 10
#define INQUIRY_SCAN_STATE_OFFSET 0x35
#define DESCRIPTOR_PIXELS_OFFSET 22
#define DESCRIPTOR_BIN_OFFSET 51
#define DESCRIPTOR_CALIBRATION_LINES_OFFSET 52
#define DESCRIPTOR_DRUM_OFFSET 64
#define MOST_LINES_OF_NO_CALIBRATION 10
#define UNCALIBRATED_LEAD_PASSES 2
#define UNCALIBRATED_LEAD_LINES_PER_PASS_AT_BIN_1 12

static const char* persona(int i) {
  static char buf[32];
  const char* s = getenv("FTIO_FAKE_DEVS");
  int k = 0;
  size_t n;
  if(!s) s = "micro";
  while(k < i && s) {
    s = strchr(s, ',');
    if(s) s++;
    k++;
  }
  if(!s) return NULL;
  n = strcspn(s, ",");
  if(n >= sizeof buf) n = sizeof buf - 1;
  memcpy(buf, s, n);
  buf[n] = 0;
  return buf;
}

static const char* persona_acting_now(const char* p) {
  if(!p) return NULL;
  if(strcmp(p, "loader-up") == 0)
    return g_upload_trailer_arrived ? "micro" : "loader";
  if(strcmp(p, "loader-gone") == 0)
    return g_upload_trailer_arrived ? "gone" : "loader";
  if(strcmp(p, "micro-late") == 0)
    return g_upload_trailer_arrived ? "micro" : "dead";
  if(strcmp(p, "loader-up-scan") == 0)
    return g_upload_trailer_arrived ? "micro-scan" : "loader";
  return p;
}

int32_t io_scsi_init(io_failure_lines_function* say, void* context) {
  (void)say;
  (void)context;
  return 0;
}

static void survive_a_closed_stdout_to_send_the_end_descriptor(void) {
  signal(SIGPIPE, SIG_IGN);
}

void io_host_init(void) {
  survive_a_closed_stdout_to_send_the_end_descriptor();
}

void io_set_device_path(const char* only_device_path_or_null) {
  g_only_device_path_or_null = only_device_path_or_null;
}

bool io_candidate_path(int32_t candidate_index, char* path,
                       size_t path_capacity_bytes) {
  if(g_only_device_path_or_null) {
    if(candidate_index > 0 ||
       strlen(g_only_device_path_or_null) >= path_capacity_bytes)
      return false;
    strcpy(path, g_only_device_path_or_null);
    return true;
  }
  if(!persona(candidate_index) || path_capacity_bytes < 16) return false;
  sprintf(path, "/dev/fake%d", (int)candidate_index);
  return true;
}

static io_scanner_handle open_path(const char* path) {
  int i;
  const char* p;
  if(sscanf(path, "/dev/fake%d", &i) != 1 ||
     !(p = persona(i)) ||
     strcmp(p, "none") == 0)
    return -1;
  return i;
}

static void log_open_or_close(const char* what, io_scanner_handle device) {
  const char* path = getenv("FTIO_FAKE_HANDLE_LOG");
  FILE* f;
  if(!path || !(f = fopen(path, "a"))) return;
  fprintf(f, "%s %d\n", what, device);
  fclose(f);
}

void io_close_scanner(io_scanner_handle device) {
  log_open_or_close("close", device);
}

uint32_t io_candidate_count(void) {
  uint32_t n = 0;
  if(g_only_device_path_or_null) return 1;
  while(persona((int)n)) n++;
  return n;
}

io_scanner_handle io_open_candidate(uint32_t candidate_index,
                                    io_failure_lines_function* say,
                                    void* context) {
  char path[IO_PATH_MAX + 1];
  (void)say;
  (void)context;
  if(io_candidate_path((int32_t)candidate_index, path, sizeof path) == false)
    return -1;
  io_scanner_handle opened = open_path(path);
  if(opened >= 0) log_open_or_close("open", opened);
  return opened;
}

static void log_cmd(io_scanner_handle device, const uint8_t* cdb, int cdb_len,
                    uint8_t dir, const uint8_t* data, uint32_t len) {
  const char* path = getenv("FTIO_FAKE_LOG");
  FILE* f;
  uint32_t i;
  if(!path || !(f = fopen(path, "a"))) return;
  fprintf(f, "%d %02x %lu ", device, dir, (unsigned long)len);
  for(i = 0; i < (uint32_t)cdb_len; i++) fprintf(f, "%02x", cdb[i]);
  if(dir == IO_TO_DEVICE) {
    fputc(' ', f);
    for(i = 0; i < len; i++) fprintf(f, "%02x", data[i]);
  }
  fputc('\n', f);
  fclose(f);
}

static bool is_upload_run_trailer(const uint8_t* cdb, uint8_t dir,
                                  uint32_t data_len) {
  return cdb[0] == WRITE_BUFFER_OPCODE &&
         dir == IO_TO_DEVICE &&
         data_len == PACKET_HEADER_BYTES;
}

static bool is_end_descriptor(const uint8_t* data, uint32_t data_len) {
  const uint8_t* pixels = data + DESCRIPTOR_PIXELS_OFFSET;
  return data_len >= DESCRIPTOR_PIXELS_OFFSET + 4 &&
         (pixels[0] | pixels[1] | pixels[2] | pixels[3]) == 0;
}

static bool has_no_calibration(const uint8_t* data, uint32_t data_len) {
  const uint8_t* lines = data + DESCRIPTOR_CALIBRATION_LINES_OFFSET;
  return data_len >= DESCRIPTOR_CALIBRATION_LINES_OFFSET + 2 &&
         (((unsigned)lines[0] << 8) | lines[1]) <= MOST_LINES_OF_NO_CALIBRATION;
}

static long uncalibrated_lead_lines_before_the_image(uint8_t bin) {
  return bin == 0 ? 0
                  : UNCALIBRATED_LEAD_PASSES *
                      (UNCALIBRATED_LEAD_LINES_PER_PASS_AT_BIN_1 / bin);
}

static uint32_t read_big_endian16_at(const uint8_t* bytes) {
  return ((uint32_t)bytes[0] << 8) | bytes[1];
}

static void write_into_the_data_segment(const uint8_t* packet,
                                        uint32_t packet_bytes) {
  uint32_t segment = read_big_endian16_at(packet + WRITE_PACKET_SEGMENT_OFFSET);
  uint32_t address = read_big_endian16_at(packet + WRITE_PACKET_ADDRESS_OFFSET);
  uint32_t data_bytes = packet_bytes - PACKET_HEADER_BYTES;
  if(packet[WRITE_PACKET_FLAGS_OFFSET] != WRITE_PACKET_FLAGS_MEMORY ||
     segment != DATA_SEGMENT ||
     address + data_bytes > DATA_SEGMENT_BYTES)
    return;
  memcpy(g_data_segment + address, packet + PACKET_HEADER_BYTES, data_bytes);
}

static void hold_write_until_the_main_loop_runs_it(const uint8_t* packet,
                                                   uint32_t packet_bytes) {
  if(packet_bytes <= PACKET_HEADER_BYTES ||
     packet_bytes > sizeof g_pending_write_packet)
    return;
  memcpy(g_pending_write_packet, packet, packet_bytes);
  g_pending_write_bytes = packet_bytes;
  g_pending_write_since_ms = g_virtual_now_ms;
  g_is_write_pending = 1;
}

static void run_the_pending_write_unless_this_command_came_too_soon(void) {
  if(g_is_write_pending == 0) return;
  g_is_write_pending = 0;
  if(g_virtual_now_ms - g_pending_write_since_ms <
     FAKE_MAIN_LOOP_RUNS_A_WRITE_AFTER_MS) {
    g_is_7639_left_set_by_a_lost_write = 1;
    return;
  }
  write_into_the_data_segment(g_pending_write_packet, g_pending_write_bytes);
}

static bool is_data_segment_read(const uint8_t* cdb) {
  return cdb[0] == READ_BUFFER_OPCODE &&
         read_big_endian16_at(cdb + 2) == DATA_SEGMENT;
}

static long read_drum_position_big_endian(const uint8_t* data) {
  const uint8_t* drum = data + DESCRIPTOR_DRUM_OFFSET;
  return ((long)drum[0] << 24) |
         ((long)drum[1] << 16) |
         ((long)drum[2] << 8) |
         (long)drum[3];
}

int32_t io_send_command(io_scanner_handle scanner, const uint8_t* cdb,
                        int32_t cdb_len, uint8_t dir, uint8_t* data,
                        uint32_t data_len, uint32_t timeout_ms) {
  static const uint8_t head[8] = {0x06, 0x00, 0x02, 0x02, 0x1f, 0, 0, 0};
  const char* p = persona_acting_now(persona(scanner));
  uint32_t i;
  (void)timeout_ms;
  log_cmd(scanner, cdb, cdb_len, dir, data, data_len);
  if(!p) return -1;
  if(strcmp(p, "gone") == 0) return -3;
  if(is_upload_run_trailer(cdb, dir, data_len) && strcmp(p, "loader") == 0)
    g_upload_trailer_arrived = 1;
  if(strncmp(p, "micro", 5) == 0) {
    run_the_pending_write_unless_this_command_came_too_soon();
    if(cdb[0] == WRITE_BUFFER_OPCODE && dir == IO_TO_DEVICE) {
      hold_write_until_the_main_loop_runs_it(data, data_len);
      return (int)data_len;
    }
  }
  if(cdb[0] == INQUIRY_OPCODE) {
    const char* id;
    if(strcmp(p, "dead") == 0) return -3;
    id = strcmp(p, "loader") == 0      ? "Imacon  SCSI Loader     L302"
         : strncmp(p, "micro", 5) == 0 ? "Imacon  FlexTight II    M333"
                                       : "ACME    Flatbed 9000    1.00";
    memset(data, 0, data_len);
    memcpy(data, head, 8);
    memcpy(data + 8, id, 28);
    if(strcmp(p, "micro-scan") == 0 && data_len > INQUIRY_SCAN_STATE_OFFSET) {
      data[INQUIRY_SCAN_STATE_OFFSET] =
        (uint8_t)scan_state_now_seeking_first_when_uncalibrated();
      return data_len < 96 ? (int)data_len : 96;
    }
    return 36;
  }
  if(dir == IO_FROM_DEVICE) {
    if(cdb[0] == SCANNER_READY_OPCODE) {
      memset(data, 0, data_len);
      if(g_next_poll_is_busy && data_len >= 1) {
        data[0] = 0x08;
        g_next_poll_is_busy = 0;
      }
      if(g_is_7639_left_set_by_a_lost_write && data_len >= 1)
        data[0] = POLL_PENDING_7639_HIGH_BYTE;
      return strcmp(p, "micro-empty") == 0 ? 0 : (int)data_len;
    }
    if(is_data_segment_read(cdb)) {
      uint32_t address = read_big_endian16_at(cdb + 4);
      if(address + data_len > DATA_SEGMENT_BYTES) return -3;
      memcpy(data, g_data_segment + address, data_len);
      return (int)data_len;
    }
    for(i = 0; i < data_len; i++) data[i] = (uint8_t)i;
    return (int)data_len;
  }
  if(cdb[0] == SET_WINDOW_OPCODE && strcmp(p, "micro-scan") == 0) {
    g_next_poll_is_busy = 1;
    g_is_7639_left_set_by_a_lost_write = 0;
    g_floods_since_set_window = 0;
    g_image_lines_since_set_window = 0;
    g_holder_lead_lines = 0;
    g_last_scan_has_no_calibration = 0;
    g_lead_lines_to_send = 0;
    g_set_window_at_ms = g_virtual_now_ms;
    g_state =
      is_end_descriptor(data, data_len) ? FAKE_STATE_IDLE : FAKE_STATE_SCANNING;
    if(g_state == FAKE_STATE_SCANNING && has_no_calibration(data, data_len)) {
      uint8_t bin = data[DESCRIPTOR_BIN_OFFSET];
      g_floods_since_set_window = 2;
      g_last_scan_has_no_calibration = 1;
      g_lead_lines_to_send = uncalibrated_lead_lines_before_the_image(bin);
    }
    if(data_len >= DESCRIPTOR_DRUM_OFFSET + 4) {
      long drum = read_drum_position_big_endian(data);
      if(drum < DRUM_STEPS_BELOW_WHICH_SCANS_START_AT_HOLDER_LOADING_END)
        g_holder_lead_lines =
          (DRUM_STEPS_BELOW_WHICH_SCANS_START_AT_HOLDER_LOADING_END - drum) *
          LEAD_LINES /
          LEAD_DRUM_STEPS;
    }
  }
  return (int)data_len;
}

const char* io_describe_last_failure(int32_t negative_io_result) {
  static char buf[32];
  if(negative_io_result == IO_SHORT_REPLY_FOUND_BY_CALLER)
    return "short reply (underrun)";
  sprintf(buf, "fake code %d", (int)negative_io_result);
  return buf;
}

typedef enum flood_kind { FLOOD_DARK, FLOOD_WHITE, FLOOD_IMAGE } flood_kind;

static flood_kind classify_flood(int floods_since_set_window) {
  if(floods_since_set_window == 0) return FLOOD_DARK;
  if(floods_since_set_window == 1) return FLOOD_WHITE;
  return FLOOD_IMAGE;
}

#define DARK_COUNTS 300
#define WHITE_COUNTS 5000

struct io_read_queue {
  uint8_t* buf;
  uint16_t blklen;
  long seq;
  flood_kind full_line_kind;
};

static uint8_t* load_image_file_once(void) {
  const char* path = getenv("FTIO_FAKE_IMAGE");
  FILE* f;
  long n;
  if(g_image_was_looked_for) return g_image_or_null;
  g_image_was_looked_for = 1;
  if(!path || !*path || !(f = fopen(path, "rb"))) return NULL;
  if(fseek(f, 0, SEEK_END) == 0 &&
     (n = ftell(f)) > 0 &&
     fseek(f, 0, SEEK_SET) == 0 &&
     (g_image_or_null = malloc((size_t)n)) != NULL) {
    if(fread(g_image_or_null, 1, (size_t)n, f) == (size_t)n) {
      g_image_size_bytes = n;
    } else {
      free(g_image_or_null);
      g_image_or_null = NULL;
    }
  }
  fclose(f);
  return g_image_or_null;
}

static void fill_little_endian_counts(uint8_t* buf, uint16_t len,
                                      unsigned counts) {
  uint16_t i;
  for(i = 0; i + 1 < len; i += 2) {
    buf[i] = (uint8_t)(counts & 0xff);
    buf[i + 1] = (uint8_t)(counts >> 8);
  }
}

static long holder_code_or_minus_one(void) {
  const char* text = getenv("FTIO_FAKE_HOLDER_CODE");
  if(!text || !*text) return 0x770C;
  if(strcmp(text, "none") == 0) return -1;
  return strtol(text, NULL, 16);
}

static bool is_start_or_stop_cell(long cell) {
  return cell == 0 || cell == CODE_CELLS - 1;
}

static int code_bit_of_even_cell(long code, long even_cell) {
  return (int)((code >> (15 - even_cell / 2)) & 1);
}

static int is_open_cell(long code, long cell) {
  if(is_start_or_stop_cell(cell)) return 1;
  if(cell % 2 == 1) return 0;
  return code_bit_of_even_cell(code, cell);
}

static void draw_holder_lead_line(uint8_t* buf, uint16_t len, long k) {
  long code = holder_code_or_minus_one();
  long pixels = len / 6, pixel;
  double origin = pixels * CODE_CENTRE_PER_666 / 666.0 -
                  CODE_CELL_PIXELS_AT_525_PPI * CODE_CELLS / 2;
  fill_little_endian_counts(buf, len, DARK_COUNTS);
  if(code < 0 || k < CODE_FIRST_LINE || k >= CODE_END_LINE) return;
  for(pixel = 0; pixel < pixels; pixel++) {
    double at = (pixel + 0.5 - origin) / CODE_CELL_PIXELS_AT_525_PPI;
    if(at >= 0 && at < CODE_CELLS && is_open_cell(code, (long)at))
      fill_little_endian_counts(buf + pixel * 6, 6, WHITE_COUNTS);
  }
}

static void copy_image_line_wrapping(uint8_t* buf, uint16_t len) {
  uint16_t i;
  long k = g_image_lines_since_set_window++;
  if(k < g_holder_lead_lines) {
    draw_holder_lead_line(buf, len, k);
    return;
  }
  long at =
    (long)(((k - g_holder_lead_lines) * (long)len) % g_image_size_bytes);
  for(i = 0; i < len; i++) {
    buf[i] = g_image_or_null[at++];
    if(at == g_image_size_bytes) at = 0;
  }
}

static void fill_full_line(flood_kind kind, uint8_t* buf, uint16_t len) {
  switch(kind) {
    case FLOOD_DARK:
      fill_little_endian_counts(buf, len, DARK_COUNTS);
      break;
    case FLOOD_WHITE:
      fill_little_endian_counts(buf, len, WHITE_COUNTS);
      break;
    case FLOOD_IMAGE:
      copy_image_line_wrapping(buf, len);
      break;
  }
}

static int filled_ring_line_before_image(uint8_t* buf, uint16_t len) {
  if(g_last_scan_has_no_calibration == 0) return 0;
  if(g_virtual_now_ms - g_set_window_at_ms < FAKE_SEEK_MS) {
    memset(buf, STALE_BYTE, len);
    return 1;
  }
  if(g_lead_lines_to_send == 0) return 0;
  g_lead_lines_to_send--;
  memset(buf, LEAD_BYTE, len);
  return 1;
}

io_read_queue* io_read_queue_open(io_scanner_handle scanner,
                                  int32_t queue_depth, const uint8_t cdb[10],
                                  uint16_t block_length_bytes,
                                  uint32_t timeout_ms,
                                  io_failure_lines_function* say,
                                  void* context) {
  const char* p = persona_acting_now(persona(scanner));
  io_read_queue* q;
  (void)queue_depth;
  (void)timeout_ms;
  (void)say;
  (void)context;
  log_cmd(scanner, cdb, 10, IO_FROM_DEVICE, NULL, block_length_bytes);
  if(!p || strcmp(p, "micro-scan") != 0 || !(q = calloc(1, sizeof *q)))
    return NULL;
  q->blklen = block_length_bytes;
  q->full_line_kind = classify_flood(g_floods_since_set_window++);
  if(!(q->buf = malloc(block_length_bytes))) {
    free(q);
    return NULL;
  }
  return q;
}

uint8_t* io_read_queue_buffer(io_read_queue* q, int32_t slot) {
  (void)slot;
  return q->buf;
}

int32_t io_read_queue_issue(io_read_queue* q, int32_t slot,
                            long sequence_number) {
  (void)q;
  (void)slot;
  (void)sequence_number;
  return 0;
}

static const uint8_t LINUX_EMPTY_READ[10] = {0xff, 0xff, 0xff, 0xff, 0xff,
                                             0xff, 0,    0,    0,    0};

io_read_result io_read_queue_wait(io_read_queue* q, int32_t slot,
                                  long sequence_number, uint32_t timeout_ms,
                                  uint32_t* received_bytes) {
  (void)slot;
  (void)timeout_ms;
  if(sequence_number % 2 == 0) {
    memcpy(q->buf, LINUX_EMPTY_READ, sizeof LINUX_EMPTY_READ);
    *received_bytes = sizeof LINUX_EMPTY_READ;
    return IO_READ_UNDERRUN;
  }
  if(q->full_line_kind == FLOOD_IMAGE &&
     filled_ring_line_before_image(q->buf, q->blklen)) {
    *received_bytes = q->blklen;
    return IO_READ_FULL;
  }
  if(load_image_file_once()) {
    fill_full_line(q->full_line_kind, q->buf, q->blklen);
    *received_bytes = q->blklen;
    return IO_READ_FULL;
  }
  memset(q->buf, 0x01, q->blklen);
  q->buf[0] = (uint8_t)(g_full_lines_sent++ & 0x7f);
  *received_bytes = q->blklen;
  return IO_READ_FULL;
}

void io_read_queue_close(io_read_queue* q, int32_t drain_in_flight_first) {
  (void)drain_in_flight_first;
  if(!q) return;
  g_next_poll_is_busy =
    getenv("FTIO_FAKE_MOVE_ENDS_BEFORE_THE_FIRST_POLL") == NULL;
  free(q->buf);
  free(q);
}

int32_t io_reset_bus_if_scanner_alone(io_scanner_handle scanner,
                                      io_failure_lines_function* say,
                                      void* context) {
  (void)scanner;
  if(say != NULL) say(context, "fake: no bus reset\n");
  return -1;
}

int32_t io_catch_ctrl_c(io_stop_function* stop) {
  (void)stop;
  return 0;
}

uint32_t io_monotonic_ms(void) { return g_virtual_now_ms; }

void io_sleep_ms(uint32_t duration_ms) { g_virtual_now_ms += duration_ms; }

void io_own_exe_path(char exe_path_or_empty[IO_PATH_MAX + 1]) {
  exe_path_or_empty[0] = 0;
}
