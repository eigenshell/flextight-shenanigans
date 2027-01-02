/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_motor_positions_page.h"
#include "ft_preview.h"
#include "ft_upload.h"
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
static long g_scanning_set_windows;
static int g_has_the_lead_read_failed;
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
#define RESTART_VARIABLE "FTIO_FAKE_RESTART"
#define RESTART_NO_ANSWER "no-answer"
#define RESTART_IGNORED "ignored"
#define RESTART_ANOTHER_LOADER "another-loader"
#define LAST_OPCODE_OF_AN_UPLOAD 0x3b
static bool g_is_restarted_into_the_loader;
static uint8_t g_loader_last_opcode = LAST_OPCODE_OF_AN_UPLOAD;
static uint8_t g_data_segment[DATA_SEGMENT_BYTES];
static uint8_t g_pending_write_packet[WRITE_PACKET_MAX_BYTES];
static uint32_t g_pending_write_bytes;
static uint32_t g_pending_write_since_ms;
static int g_is_write_pending;
static int g_is_7639_left_set_by_a_lost_write;
static int g_last_scan_has_no_calibration;
static uint32_t g_set_window_at_ms;
static long g_lead_lines_to_send;

#define DRUM_MODE_AND_ENABLE_AT 0x7557
#define DRUM_ENABLE_AT 0x7558
#define RING_FLUSH_AT 0x7632
#define DRUM_POSITION_AT 0x8ed0
#define DRUM_TARGET_AT 0x8ed4
#define CCD_POSITION_AT 0x8ed8
#define CCD_TARGET_AT 0x8edc
#define LENS_POSITION_AT 0x8ee0
#define LENS_TARGET_AT 0x8ee4
#define DRUM_UNITS_PER_INCH 28800.8
#define DRUM_OFFSET_MULTIPLIER 3
static bool g_are_ring_lines_stale;
static long g_drum_zero_units;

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
#define CODE_CENTRE_PIXEL_AT_525_PPI 313.0
#define CODE_CELL_PIXELS_AT_525_PPI 16.25
#define CODE_CELLS 33
#define CODE_DRAWN_AT_PPI 525.0
#define CODE_DRAWN_AT_BIN 12
#define CODE_DRAWN_AT_FIRST_PIXEL 2.0

#define WRITE_BUFFER_OPCODE 0x3b
#define READ_BUFFER_OPCODE 0x3c
#define INQUIRY_OPCODE 0x12
#define SCANNER_READY_OPCODE 0xdf
#define SET_WINDOW_OPCODE 0x24
#define PACKET_HEADER_BYTES 10
#define INQUIRY_SCAN_STATE_OFFSET 0x35
#define DESCRIPTOR_PIXELS_OFFSET FT_SET_WINDOW_PIXELS_BE32_OFFSET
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

static bool is_restart_said_to_be(const char* wanted) {
  const char* said = getenv(RESTART_VARIABLE);
  return said != NULL && strcmp(said, wanted) == 0;
}

static const char* persona_acting_until_a_restart(const char* p) {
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

static const char* persona_acting_now(const char* p) {
  if(!p) return NULL;
  const char* acting = persona_acting_until_a_restart(p);
  if(g_is_restarted_into_the_loader == false ||
     strncmp(acting, "micro", 5) != 0)
    return acting;
  return is_restart_said_to_be(RESTART_NO_ANSWER) ? "gone" : "loader";
}

int32_t io_scsi_init(io_failure_lines_function* say, void* context) {
  (void)say;
  (void)context;
  return 0;
}

static void survive_a_closed_stdout_to_send_the_end_descriptor(void) {
#ifdef SIGPIPE
  signal(SIGPIPE, SIG_IGN);
#endif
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

static uint32_t read_data_segment32(uint32_t at) {
  return (uint32_t)g_data_segment[at] |
         ((uint32_t)g_data_segment[at + 1] << 8) |
         ((uint32_t)g_data_segment[at + 2] << 16) |
         ((uint32_t)g_data_segment[at + 3] << 24);
}

static void write_data_segment32(uint32_t at, uint32_t value) {
  for(uint32_t byte = 0; byte < 4; byte++) {
    g_data_segment[at + byte] = (uint8_t)(value >> (8 * byte));
  }
}

static bool is_drum_scanning(void) {
  return g_data_segment[DRUM_MODE_AND_ENABLE_AT] == 0 &&
         g_data_segment[DRUM_ENABLE_AT] == 1;
}

static void move_the_motors_as_poked(uint32_t address);

static void write_into_the_data_segment(const uint8_t* packet,
                                        uint32_t packet_bytes) {
  uint32_t segment = read_big_endian16_at(packet + WRITE_PACKET_SEGMENT_OFFSET);
  uint32_t address = read_big_endian16_at(packet + WRITE_PACKET_ADDRESS_OFFSET);
  uint32_t data_bytes = packet_bytes - PACKET_HEADER_BYTES;
  if(segment == FT_LOADER_VARIABLES_SEGMENT &&
     address == FT_LOADER_LAST_OPCODE_OFFSET)
    g_loader_last_opcode = packet[PACKET_HEADER_BYTES];
  if(packet[WRITE_PACKET_FLAGS_OFFSET] != WRITE_PACKET_FLAGS_MEMORY ||
     segment != DATA_SEGMENT ||
     address + data_bytes > DATA_SEGMENT_BYTES)
    return;
  memcpy(g_data_segment + address, packet + PACKET_HEADER_BYTES, data_bytes);
  move_the_motors_as_poked(address);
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

static bool is_restart_into_the_loader(const uint8_t* packet,
                                       uint32_t packet_bytes) {
  static const uint8_t CALL_THE_RESET_VECTOR[PACKET_HEADER_BYTES] = {
    0x00, 0xf0, 0x00, 0xff, 0xf0};
  return packet_bytes == PACKET_HEADER_BYTES &&
         memcmp(packet, CALL_THE_RESET_VECTOR, PACKET_HEADER_BYTES) == 0;
}

static void restart_into_the_loader(void) {
  g_is_restarted_into_the_loader =
    is_restart_said_to_be(RESTART_IGNORED) == false;
}

static bool is_loader_inquiry_template_read(const uint8_t* cdb) {
  return cdb[0] == READ_BUFFER_OPCODE &&
         read_big_endian16_at(cdb + 2) == FT_LOADER_INQUIRY_TEMPLATE_SEGMENT &&
         read_big_endian16_at(cdb + 4) == FT_LOADER_INQUIRY_TEMPLATE_OFFSET;
}

static bool is_loader_last_opcode_read(const uint8_t* cdb) {
  return cdb[0] == READ_BUFFER_OPCODE &&
         read_big_endian16_at(cdb + 2) == FT_LOADER_VARIABLES_SEGMENT &&
         read_big_endian16_at(cdb + 4) == FT_LOADER_LAST_OPCODE_OFFSET;
}

static void read_the_loader_inquiry_template(uint8_t* data, uint32_t data_len) {
  static const char LOADER_ID[] = "Imacon  SCSI Loader     L302";
  static const char ANOTHER_LOADER_ID[] = "Imacon  SCSI Loader     L200";
  const char* id = is_restart_said_to_be(RESTART_ANOTHER_LOADER)
                     ? ANOTHER_LOADER_ID
                     : LOADER_ID;
  memset(data, 0, data_len);
  if(data_len >= FT_LOADER_INQUIRY_TEMPLATE_BYTES)
    memcpy(data + 8, id, sizeof LOADER_ID - 1);
}

static bool is_data_segment_read(const uint8_t* cdb) {
  return cdb[0] == READ_BUFFER_OPCODE &&
         read_big_endian16_at(cdb + 2) == DATA_SEGMENT;
}

#define FACTORY_PAGE_SEGMENT_HIGH_BYTE 0xd8
#define MOTOR_POSITIONS_SEGMENT_HIGH_BYTE 0xe0
#define MISREAD_DIGIT_AT 0x100
#define FACTORY_PAGE_SCANNER_ID_OFFSET 0x37

static uint32_t g_scanner_id_reads;

static bool is_this_scanner_id_read_misread(void) {
  const char* misread = getenv("FTIO_FAKE_SCANNER_ID_READ_MISREAD");
  g_scanner_id_reads++;
  return misread != NULL && strtoul(misread, NULL, 10) == g_scanner_id_reads;
}

static void put_the_scanner_id_into_a_factory_page_read(const uint8_t* cdb,
                                                        uint8_t* data,
                                                        uint32_t data_len) {
  const char* scanner_id = getenv("FTIO_FAKE_SCANNER_ID");
  if(scanner_id == NULL ||
     cdb[0] != READ_BUFFER_OPCODE ||
     cdb[2] != FACTORY_PAGE_SEGMENT_HIGH_BYTE) {
    return;
  }
  uint32_t address = ((uint32_t)cdb[3] << 16) | read_big_endian16_at(cdb + 4);
  for(uint32_t i = 0; scanner_id[i] != '\0'; i++) {
    uint32_t at = FACTORY_PAGE_SCANNER_ID_OFFSET + i;
    if(at >= address && at - address < data_len) {
      data[at - address] = (uint8_t)scanner_id[i];
    }
  }
  if(is_this_scanner_id_read_misread() &&
     FACTORY_PAGE_SCANNER_ID_OFFSET >= address) {
    data[FACTORY_PAGE_SCANNER_ID_OFFSET - address] = 'q';
  }
}

static uint32_t read_environment_number_or(const char* name,
                                           uint32_t otherwise) {
  const char* text = getenv(name);
  return text != NULL ? (uint32_t)strtoul(text, NULL, 10) : otherwise;
}

static bool read_motor_positions_page_file(uint8_t* page, size_t length) {
  const char* path = getenv("FTIO_FAKE_MOTOR_POSITIONS_PAGE");
  FILE* file = path != NULL ? fopen(path, "rb") : NULL;
  if(file == NULL) return false;
  size_t copied = fread(page, 1, length, file);
  fclose(file);
  if(copied < length) memset(page + copied, 0xff, length - copied);
  return true;
}

static int32_t get_ccd_centre_pixel(void) {
  static int32_t centre_or_0_not_read;
  if(centre_or_0_not_read != 0) return centre_or_0_not_read;
  uint8_t page[FT_MOTOR_POSITIONS_PAGE_BYTES];
  ft_motor_positions_page positions;
  centre_or_0_not_read = FT_DEFAULT_CCD_CENTRE_PIXEL;
  if(read_motor_positions_page_file(page, sizeof page) &&
     ft_read_motor_positions_page(page, sizeof page, &positions)) {
    centre_or_0_not_read = ft_get_usable_ccd_centre_pixel(
      positions.slot_ccd_optic_drum_steps[FT_MOTOR_POSITIONS_CCD_CENTRE_SLOT]
                                         [FT_MOTOR_POSITIONS_DRUM]);
  }
  return centre_or_0_not_read;
}

static bool is_motor_positions_read(const uint8_t* cdb) {
  return cdb[0] == READ_BUFFER_OPCODE &&
         cdb[2] == MOTOR_POSITIONS_SEGMENT_HIGH_BYTE &&
         cdb[3] == 0 &&
         read_big_endian16_at(cdb + 4) == 0;
}

static void put_the_motor_positions_into(uint8_t* data, uint32_t data_len) {
  if(read_motor_positions_page_file(data, data_len) == false) return;
  static uint32_t reads;
  reads++;
  if(read_environment_number_or("FTIO_FAKE_MOTOR_POSITIONS_READ_MISREAD", 0) ==
       reads &&
     data_len > MISREAD_DIGIT_AT) {
    data[MISREAD_DIGIT_AT] ^= 1;
  }
}

#define FAULTY_TABLE_SEGMENT_HIGH_BYTE 0xe0
#define FAULTY_TABLE_OFFSET 0x400
#define ERASED_FLASH_BYTE 0xff
#define FAULTY_TABLE_FILE_VARIABLE "FTIO_FAKE_FAULTY_TABLE"
#define FAULTY_TABLE_LONGEST_READ_VARIABLE \
  "FTIO_FAKE_FAULTY_TABLE_LONGER_READS_FAIL"
#define FAULTY_TABLE_LONGEST_REPLY_VARIABLE \
  "FTIO_FAKE_FAULTY_TABLE_REPLIES_AT_MOST"
static const char TABLE_WITHOUT_ENTRIES[] =
  "Faul Pixs\0  0\n  0\n  0\n100\t  0\n100\t  0\n100\t  0\n0\n";
#define TABLE_WITHOUT_ENTRIES_BYTES (sizeof TABLE_WITHOUT_ENTRIES - 1)

static bool is_faulty_table_read(const uint8_t* cdb) {
  return cdb[0] == READ_BUFFER_OPCODE &&
         cdb[2] == FAULTY_TABLE_SEGMENT_HIGH_BYTE &&
         cdb[3] == 0 &&
         read_big_endian16_at(cdb + 4) == FAULTY_TABLE_OFFSET;
}

static int32_t read_the_faulty_table(uint8_t* data, uint32_t data_len) {
  if(data_len >
     read_environment_number_or(FAULTY_TABLE_LONGEST_READ_VARIABLE, data_len)) {
    return -3;
  }
  memset(data, ERASED_FLASH_BYTE, data_len);
  const char* path = getenv(FAULTY_TABLE_FILE_VARIABLE);
  if(path == NULL) {
    memcpy(data, TABLE_WITHOUT_ENTRIES,
           data_len < TABLE_WITHOUT_ENTRIES_BYTES
             ? data_len
             : TABLE_WITHOUT_ENTRIES_BYTES);
  } else {
    FILE* file = fopen(path, "rb");
    if(file == NULL) return -3;
    size_t bytes_before_the_erased_flash = fread(data, 1, data_len, file);
    (void)bytes_before_the_erased_flash;
    fclose(file);
  }
  uint32_t longest =
    read_environment_number_or(FAULTY_TABLE_LONGEST_REPLY_VARIABLE, data_len);
  return (int32_t)(data_len < longest ? data_len : longest);
}

static long read_drum_position_big_endian(const uint8_t* data) {
  const uint8_t* drum = data + DESCRIPTOR_DRUM_OFFSET;
  return ((long)drum[0] << 24) |
         ((long)drum[1] << 16) |
         ((long)drum[2] << 8) |
         (long)drum[3];
}

#define DESCRIPTOR_RESOLUTION_BE32_OFFSET FT_SET_WINDOW_RESOLUTION_BE32_OFFSET
#define DESCRIPTOR_FIRST_PIXEL_BE32_OFFSET FT_SET_WINDOW_FIRST_PIXEL_BE32_OFFSET
#define DESCRIPTOR_FIRST_LINE_BE32_OFFSET 18
#define RESOLUTION_FIELD_PER_PPI 10000.0
#define PREVIEW_PPI 525.0

typedef struct film_window {
  double ppi;
  uint32_t bin;
  uint32_t first_pixel;
  int64_t first_line;
} film_window;

static film_window g_film_window = {.ppi = PREVIEW_PPI, .bin = 1};
static bool g_is_film_window_new = true;

static uint32_t read_big_endian32_at(const uint8_t* bytes) {
  return ((uint32_t)bytes[0] << 24) |
         ((uint32_t)bytes[1] << 16) |
         ((uint32_t)bytes[2] << 8) |
         (uint32_t)bytes[3];
}

static void remember_film_window(const uint8_t* data, uint32_t data_len) {
  if(data_len <= DESCRIPTOR_BIN_OFFSET) return;
  uint32_t resolution =
    read_big_endian32_at(data + DESCRIPTOR_RESOLUTION_BE32_OFFSET);
  uint8_t bin = data[DESCRIPTOR_BIN_OFFSET];
  g_film_window.ppi =
    resolution > 0 ? resolution / RESOLUTION_FIELD_PER_PPI : PREVIEW_PPI;
  g_film_window.bin = bin > 0 ? bin : 1;
  g_film_window.first_pixel =
    read_big_endian32_at(data + DESCRIPTOR_FIRST_PIXEL_BE32_OFFSET);
  g_film_window.first_line =
    read_big_endian32_at(data + DESCRIPTOR_FIRST_LINE_BE32_OFFSET);
  g_is_film_window_new = true;
}

#define FOCUS_STEPS_VARIABLE "FTIO_FAKE_FOCUS_STEPS"
#define BLUR_PIXELS_PER_DEPTH_OF_FIELD 2.0
#define BLUR_PIXELS_MAX 32.0

static uint32_t g_blur_pixels;

static void blur_as_the_ccd_stands_at(double ccd) {
  g_blur_pixels = 0;
  const char* text = getenv(FOCUS_STEPS_VARIABLE);
  if(text == NULL) return;
  double scale_ppi = g_film_window.ppi * g_film_window.bin;
  int64_t curve_ccd = 0;
  int64_t curve_lens = 0;
  if(ft_find_optics_positions(&ft_lens_default, scale_ppi, &curve_ccd,
                              &curve_lens) != 0) {
    return;
  }
  double away = fabs(ccd - (double)curve_ccd - atof(text));
  double depth = ft_estimate_depth_of_field95_steps(&ft_lens_default, scale_ppi,
                                                    (int32_t)g_film_window.bin);
  if(depth > 0) {
    g_blur_pixels = (uint32_t)fmin(
      BLUR_PIXELS_MAX, away / depth * BLUR_PIXELS_PER_DEPTH_OF_FIELD);
  }
}

static double get_drum_units_per_line(void) {
  return DRUM_UNITS_PER_INCH / g_film_window.ppi;
}

static void put_the_motors_where_the_window_wants_them(const uint8_t* data,
                                                       uint32_t data_len) {
  if(data_len < DESCRIPTOR_DRUM_OFFSET + 4) return;
  uint32_t ccd = read_big_endian32_at(data + FT_SET_WINDOW_CCD_BE32_OFFSET);
  uint32_t lens = read_big_endian32_at(data + FT_SET_WINDOW_LENS_BE32_OFFSET);
  blur_as_the_ccd_stands_at(ccd);
  write_data_segment32(CCD_POSITION_AT, ccd);
  write_data_segment32(CCD_TARGET_AT, ccd);
  write_data_segment32(LENS_POSITION_AT, lens);
  write_data_segment32(LENS_TARGET_AT, lens);
  g_drum_zero_units =
    DRUM_OFFSET_MULTIPLIER * read_drum_position_big_endian(data);
  write_data_segment32(DRUM_POSITION_AT,
                       (uint32_t)lround((double)g_drum_zero_units +
                                        (double)g_film_window.first_line *
                                          get_drum_units_per_line()));
  g_data_segment[DRUM_MODE_AND_ENABLE_AT] = 0;
  g_data_segment[DRUM_ENABLE_AT] = 1;
}

static void bring_the_drum_home(void) {
  g_state = FAKE_STATE_IDLE;
  g_data_segment[DRUM_MODE_AND_ENABLE_AT] = 0;
  g_data_segment[DRUM_ENABLE_AT] = 0;
  write_data_segment32(DRUM_POSITION_AT, 0);
}

static void film_starts_where_the_drum_stands(void) {
  double from_line_0 = (double)(int32_t)read_data_segment32(DRUM_POSITION_AT) -
                       (double)g_drum_zero_units;
  g_film_window.first_line = lround(from_line_0 / get_drum_units_per_line());
  g_image_lines_since_set_window = 0;
  g_holder_lead_lines = 0;
  g_is_film_window_new = true;
}

static void move_the_motors_as_poked(uint32_t address) {
  bool is_seeking = g_data_segment[DRUM_MODE_AND_ENABLE_AT] == 1 &&
                    g_data_segment[DRUM_ENABLE_AT] == 1;
  switch(address) {
    case RING_FLUSH_AT:
      g_data_segment[RING_FLUSH_AT] = 0;
      g_are_ring_lines_stale = false;
      return;
    case CCD_TARGET_AT:
      write_data_segment32(CCD_POSITION_AT, read_data_segment32(CCD_TARGET_AT));
      blur_as_the_ccd_stands_at(read_data_segment32(CCD_TARGET_AT));
      break;
    case LENS_TARGET_AT:
      write_data_segment32(LENS_POSITION_AT,
                           read_data_segment32(LENS_TARGET_AT));
      break;
    case DRUM_MODE_AND_ENABLE_AT:
    case DRUM_TARGET_AT:
      if(is_seeking == false) break;
      write_data_segment32(DRUM_POSITION_AT,
                           read_data_segment32(DRUM_TARGET_AT));
      film_starts_where_the_drum_stands();
      break;
    default:
      return;
  }
  g_are_ring_lines_stale = true;
}

static long take_image_line_index(void) {
  long k = g_image_lines_since_set_window;
  if(is_drum_scanning() == false) return k;
  g_image_lines_since_set_window++;
  write_data_segment32(
    DRUM_POSITION_AT, (uint32_t)lround((double)g_drum_zero_units +
                                       (double)(g_film_window.first_line +
                                                g_image_lines_since_set_window -
                                                g_holder_lead_lines) *
                                         get_drum_units_per_line()));
  return k;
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
  if(is_upload_run_trailer(cdb, dir, data_len) && strcmp(p, "loader") == 0) {
    g_upload_trailer_arrived = 1;
    g_is_restarted_into_the_loader = false;
    g_loader_last_opcode = LAST_OPCODE_OF_AN_UPLOAD;
  }
  if(strncmp(p, "micro", 5) == 0) {
    run_the_pending_write_unless_this_command_came_too_soon();
    if(cdb[0] == WRITE_BUFFER_OPCODE && dir == IO_TO_DEVICE) {
      if(is_restart_into_the_loader(data, data_len)) restart_into_the_loader();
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
    if(is_loader_inquiry_template_read(cdb)) {
      read_the_loader_inquiry_template(data, data_len);
      return (int)data_len;
    }
    if(is_faulty_table_read(cdb)) return read_the_faulty_table(data, data_len);
    for(i = 0; i < data_len; i++) data[i] = (uint8_t)i;
    if(is_loader_last_opcode_read(cdb)) data[0] = g_loader_last_opcode;
    put_the_scanner_id_into_a_factory_page_read(cdb, data, data_len);
    if(is_motor_positions_read(cdb)) {
      put_the_motor_positions_into(data, data_len);
    }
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
    if(g_state == FAKE_STATE_IDLE) bring_the_drum_home();
    if(g_state == FAKE_STATE_SCANNING) {
      g_scanning_set_windows++;
      remember_film_window(data, data_len);
      put_the_motors_where_the_window_wants_them(data, data_len);
      g_are_ring_lines_stale = false;
    }
    if(data_len >= DESCRIPTOR_DRUM_OFFSET + 4) {
      long drum = read_drum_position_big_endian(data);
      if(drum < DRUM_STEPS_BELOW_WHICH_SCANS_START_AT_HOLDER_LOADING_END)
        g_holder_lead_lines = (long)floor(
          (DRUM_STEPS_BELOW_WHICH_SCANS_START_AT_HOLDER_LOADING_END - drum) *
            LEAD_LINES /
            (double)LEAD_DRUM_STEPS *
            g_film_window.ppi /
            CODE_DRAWN_AT_PPI +
          1e-9);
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
  const char* later = getenv("FTIO_FAKE_HOLDER_CODE_AFTER_THE_FIRST_PASS");
  const char* text = later && *later && g_scanning_set_windows > 1
                       ? later
                       : getenv("FTIO_FAKE_HOLDER_CODE");
  if(!text || !*text) return 0x770C;
  if(strcmp(text, "none") == 0) return -1;
  return strtol(text, NULL, 16);
}

static long holder_code_on_the_line_or_minus_one(long line_at_525_ppi) {
  const char* second = getenv("FTIO_FAKE_HOLDER_CODE_SECOND");
  bool is_lower_half = line_at_525_ppi >= (CODE_FIRST_LINE + CODE_END_LINE) / 2;
  if(is_lower_half && second && *second) return strtol(second, NULL, 16);
  return holder_code_or_minus_one();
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

static double get_code_centre_across_mm(void) {
  double ccd_pixel = ft_get_ccd_pixel_from_output(
    CODE_DRAWN_AT_FIRST_PIXEL, CODE_CENTRE_PIXEL_AT_525_PPI, CODE_DRAWN_AT_BIN);
  return ft_get_across_mm_from_ccd_pixel(
    ccd_pixel, CODE_DRAWN_AT_PPI * CODE_DRAWN_AT_BIN, get_ccd_centre_pixel());
}

static double get_code_centre_output_pixel(void) {
  double scale_ppi = g_film_window.ppi * g_film_window.bin;
  double ccd_pixel = ft_get_ccd_pixel_from_mm(
    get_code_centre_across_mm(), scale_ppi, get_ccd_centre_pixel());
  double first_ccd_pixel = ft_get_ccd_pixel_from_output(
    g_film_window.first_pixel, 0, g_film_window.bin);
  return (ccd_pixel - first_ccd_pixel) / g_film_window.bin;
}

static void draw_holder_lead_line(uint8_t* buf, uint16_t len, long k) {
  long pixels = len / 6, pixel;
  double per_525_ppi_pixel = g_film_window.ppi / CODE_DRAWN_AT_PPI;
  long code =
    holder_code_on_the_line_or_minus_one((long)(k / per_525_ppi_pixel));
  double cell_pixels = CODE_CELL_PIXELS_AT_525_PPI * per_525_ppi_pixel;
  double origin = get_code_centre_output_pixel() - cell_pixels * CODE_CELLS / 2;
  fill_little_endian_counts(buf, len, DARK_COUNTS);
  if(code < 0 ||
     k < CODE_FIRST_LINE * per_525_ppi_pixel ||
     k >= CODE_END_LINE * per_525_ppi_pixel)
    return;
  for(pixel = 0; pixel < pixels; pixel++) {
    double at = (pixel + 0.5 - origin) / cell_pixels;
    if(at >= 0 && at < CODE_CELLS && is_open_cell(code, (long)at))
      fill_little_endian_counts(buf + pixel * 6, 6, WHITE_COUNTS);
  }
}

static void copy_image_line_wrapping(uint8_t* buf, uint16_t len) {
  uint16_t i;
  long k = take_image_line_index();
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

#define FILM_MODE_VARIABLE "FTIO_FAKE_FILM"
#define FILM_MODE_STRIP "strip"
#define FILM_MODE_MARKS "marks"
#define SHORT_FRAMES_VARIABLE "FTIO_FAKE_FILM_FRAME_LENGTH_MM"
#define FILM_MARKS_VARIABLE "FTIO_FAKE_FILM_MARKS_ACROSS_MM"
#define FILM_MARKS_MOST 16
#define FILM_MARK_WIDTH_MM 0.2
#define BYTES_PER_PIXEL 6
#define CHANNELS 3
#define MM_PER_INCH 25.4

#define FILM_WIDTH_MM 35.0
#define FILM_CENTRE_ACROSS_MM 15.5
#define FILM_START_ALONG_MM 1.0
#define FILM_END_ALONG_MM 217.0
#define FRAME_COUNT 6
#define FRAME_FIRST_ALONG_MM 4.0
#define FRAME_LENGTH_ALONG_MM 36.0
#define FRAME_GAP_ALONG_MM 2.0
#define FRAME_PITCH_ALONG_MM (FRAME_LENGTH_ALONG_MM + FRAME_GAP_ALONG_MM)
#define LAST_FRAME_LENGTH_ALONG_MM 20.0
#define FRAME_WIDTH_ACROSS_MM 24.0
#define SPROCKET_FIRST_ALONG_MM 1.3
#define SPROCKET_PITCH_ALONG_MM 4.75
#define SPROCKET_LENGTH_ALONG_MM 2.794
#define SPROCKET_WIDTH_ACROSS_MM 1.981
#define SPROCKET_FROM_FILM_EDGE_MM 2.01
#define SPROCKET_CORNER_RADIUS_MM 0.5
#define EDGE_LABEL_FROM_FRAME_MM 0.3
#define EDGE_LABEL_CELL_MM 0.2
#define EDGE_LABEL_FIRST_ALONG_MM 19.0
#define EDGE_LABEL_PITCH_ALONG_MM 19.0
#define EDGE_LABEL_COUNT 12
#define EDGE_LABEL_TEXT_BYTES 8
#define EDGE_BARS_FROM_FILM_EDGE_MM 0.6
#define EDGE_BARS_WIDTH_MM 1.0
#define EDGE_BAR_ALONG_MM 0.25
#define EDGE_BAR_HASH_MULTIPLIER 2654435761u
#define EDGE_BAR_HASH_SHIFT 13
#define EDGE_PRINT_EXPOSURE 0.7

#define ORANGE_MASK_RED_DENSITY 0.21
#define ORANGE_MASK_GREEN_DENSITY 0.40
#define ORANGE_MASK_BLUE_DENSITY 0.60
#define NEGATIVE_GAMMA 0.6
#define DARKEST_EXPOSURE 0.01
#define EXPOSURE_LEVELS 4096

#define CAPTION_TOP_MM 23.1
#define CAPTION_BOTTOM_MM 23.8
#define CAPTION_TEXT_TOP_MM 23.2
#define CAPTION_LEFT_MM 0.6
#define CAPTION_CELL_MM 0.1

#define GLYPH_ROWS 5
#define GLYPH_COLUMNS 3
#define GLYPH_ADVANCE_COLUMNS 4
#define ASCII_CHARACTERS 128

static const char GLYPH_CHARACTERS[] =
  "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-./";
static const uint16_t GLYPH_BITS[] = {
  0x7b6f, 0x2c97, 0x73e7, 0x73cf, 0x5bc9, 0x79cf, 0x79ef, 0x7252,
  0x7bef, 0x7bcf, 0x2bed, 0x6bae, 0x3923, 0x6b6e, 0x79a7, 0x79a4,
  0x396b, 0x5bed, 0x7497, 0x126a, 0x5bad, 0x4927, 0x5fed, 0x6b6d,
  0x2b6a, 0x6ba4, 0x2b73, 0x6bad, 0x388e, 0x7492, 0x5b6f, 0x5b6a,
  0x5bfd, 0x5aad, 0x5a92, 0x72a7, 0x01c0, 0x0002, 0x12a4};
typedef char
  GLYPH_BITS_match_GLYPH_CHARACTERS[sizeof GLYPH_BITS / sizeof GLYPH_BITS[0] ==
                                        sizeof GLYPH_CHARACTERS - 1
                                      ? 1
                                      : -1];

static uint16_t g_glyph_bits_by_character[ASCII_CHARACTERS];
static bool g_are_glyphs_ready;

static void prepare_glyphs(void) {
  if(g_are_glyphs_ready) return;
  for(uint32_t index = 0; index < sizeof GLYPH_CHARACTERS - 1; index++) {
    uint8_t character = (uint8_t)GLYPH_CHARACTERS[index];
    g_glyph_bits_by_character[character] = GLYPH_BITS[index];
  }
  g_are_glyphs_ready = true;
}

static uint32_t get_glyph_column_bits(char character, uint32_t glyph_column) {
  uint16_t bits = g_glyph_bits_by_character[(uint8_t)character & 0x7f];
  uint32_t column_bits = 0;
  for(uint32_t row = 0; row < GLYPH_ROWS; row++) {
    uint32_t shift = (GLYPH_ROWS - 1 - row) * GLYPH_COLUMNS +
                     (GLYPH_COLUMNS - 1 - glyph_column);
    column_bits |= (uint32_t)((bits >> shift) & 1) << row;
  }
  return column_bits;
}

static bool is_text_ink(const char* text, double u_mm, double v_mm,
                        double left_mm, double top_mm, double cell_mm) {
  double column = (u_mm - left_mm) / cell_mm;
  double row = (v_mm - top_mm) / cell_mm;
  if(column < 0 || row < 0 || row >= GLYPH_ROWS) return false;
  uint32_t column_index = (uint32_t)column;
  uint32_t character_index = column_index / GLYPH_ADVANCE_COLUMNS;
  uint32_t glyph_column = column_index % GLYPH_ADVANCE_COLUMNS;
  if(glyph_column >= GLYPH_COLUMNS) return false;
  if(memchr(text, 0, character_index + 1) != NULL) return false;
  uint32_t column_bits =
    get_glyph_column_bits(text[character_index], glyph_column);
  return ((column_bits >> (uint32_t)row) & 1) != 0;
}

static double get_fraction(double value) { return value - floor(value); }

static bool is_on_line_grid(double position_mm, double pitch_mm,
                            double line_mm) {
  return get_fraction(position_mm / pitch_mm) * pitch_mm < line_mm;
}

static bool is_odd_cell(double u_mm, double v_mm, double cell_mm) {
  int64_t sum = (int64_t)floor(u_mm / cell_mm) + (int64_t)floor(v_mm / cell_mm);
  return (sum & 1) != 0;
}

static bool is_inside_rectangle(double u_mm, double v_mm, double left_mm,
                                double top_mm, double right_mm,
                                double bottom_mm) {
  return u_mm >= left_mm &&
         u_mm < right_mm &&
         v_mm >= top_mm &&
         v_mm < bottom_mm;
}

static double get_distance_squared(double u_mm, double v_mm, double centre_u_mm,
                                   double centre_v_mm) {
  double du = u_mm - centre_u_mm;
  double dv = v_mm - centre_v_mm;
  return du * du + dv * dv;
}

static bool is_inside_circle(double u_mm, double v_mm, double centre_u_mm,
                             double centre_v_mm, double radius_mm) {
  return get_distance_squared(u_mm, v_mm, centre_u_mm, centre_v_mm) <
         radius_mm * radius_mm;
}

static bool is_inside_ellipse(double u_mm, double v_mm, double centre_u_mm,
                              double centre_v_mm, double radius_u_mm,
                              double radius_v_mm) {
  double du = (u_mm - centre_u_mm) / radius_u_mm;
  double dv = (v_mm - centre_v_mm) / radius_v_mm;
  return du * du + dv * dv < 1.0;
}

static bool is_on_bird(double u_mm, double v_mm, double centre_u_mm,
                       double centre_v_mm, double half_span_mm) {
  double from_centre_mm = fabs(u_mm - centre_u_mm);
  return from_centre_mm < half_span_mm &&
         fabs(v_mm -
              centre_v_mm +
              0.45 * (half_span_mm - from_centre_mm) -
              0.45 * half_span_mm) < 0.035;
}

static void set_exposure(double* exposure, double red, double green,
                         double blue) {
  exposure[0] = red;
  exposure[1] = green;
  exposure[2] = blue;
}

static void draw_house(double u, double v, double* exposure) {
  bool is_chimney = is_inside_rectangle(u, v, 21.6, 6.6, 22.8, 9.6);
  bool is_roof =
    v >= 6.5 && v < 11.0 && fabs(u - 19.0) <= (v - 6.5) * 6.0 / 4.5;
  if(is_chimney) {
    bool is_joint =
      is_on_line_grid(v, 0.3, 0.035) || is_on_line_grid(u - 21.6, 0.6, 0.035);
    if(is_joint)
      set_exposure(exposure, 0.5, 0.45, 0.42);
    else
      set_exposure(exposure, 0.6, 0.28, 0.2);
  } else if(is_roof) {
    double course = floor(v / 0.3);
    bool is_tile_edge =
      is_on_line_grid(v, 0.3, 0.035) ||
      is_on_line_grid(u + 0.3 * fmod(course, 2.0), 0.6, 0.035);
    if(is_tile_edge)
      set_exposure(exposure, 0.42, 0.12, 0.1);
    else
      set_exposure(exposure, 0.72, 0.22, 0.16);
  } else if(is_inside_rectangle(u, v, 14.0, 11.0, 24.0, 19.0)) {
    double course = floor(v / 0.35);
    bool is_mortar = is_on_line_grid(v, 0.35, 0.04) ||
                     is_on_line_grid(u + 0.35 * fmod(course, 2.0), 0.7, 0.04);
    if(is_mortar)
      set_exposure(exposure, 0.62, 0.6, 0.56);
    else
      set_exposure(exposure, 0.9, 0.82, 0.66);
  } else {
    return;
  }
  if(is_inside_rectangle(u, v, 18.0, 15.0, 20.0, 19.0)) {
    if(is_inside_circle(u, v, 19.6, 17.1, 0.13)) {
      set_exposure(exposure, 0.92, 0.8, 0.3);
    } else if(is_on_line_grid(u - 18.0, 0.5, 0.03)) {
      set_exposure(exposure, 0.3, 0.17, 0.08);
    } else {
      set_exposure(exposure, 0.45, 0.27, 0.12);
    }
    return;
  }
  for(uint32_t window = 0; window < 2; window++) {
    double left = window == 0 ? 15.0 : 21.0;
    if(is_inside_rectangle(u, v, left, 12.3, left + 2.0, 14.3) == false) {
      continue;
    }
    bool is_frame = is_inside_rectangle(u, v, left + 0.12, 12.42, left + 1.88,
                                        14.18) == false ||
                    fabs(u - left - 1.0) < 0.03 ||
                    fabs(v - 13.3) < 0.03;
    if(is_frame)
      set_exposure(exposure, 0.95, 0.95, 0.92);
    else if(get_fraction((u + v) / 0.9) < 0.1) {
      set_exposure(exposure, 0.8, 0.88, 0.95);
    } else {
      set_exposure(exposure, 0.55, 0.72, 0.9);
    }
  }
}

static void draw_tree_and_fence(double u, double v, double* exposure) {
  bool is_crown = is_inside_circle(u, v, 30.4, 11.5, 2.7) ||
                  is_inside_circle(u, v, 28.7, 13.0, 1.9) ||
                  is_inside_circle(u, v, 32.1, 13.0, 1.9);
  if(is_crown) {
    if(get_fraction(u * 7.0 + floor(v * 6.0) * 0.37) < 0.3) {
      set_exposure(exposure, 0.25, 0.55, 0.22);
    } else {
      set_exposure(exposure, 0.14, 0.42, 0.16);
    }
  } else if(is_inside_rectangle(u, v, 30.0, 13.0, 30.8, 19.5)) {
    if(is_on_line_grid(u, 0.15, 0.03))
      set_exposure(exposure, 0.25, 0.15, 0.07);
    else
      set_exposure(exposure, 0.4, 0.26, 0.12);
  } else if(is_inside_rectangle(u, v, 1.5, 16.2, 12.5, 19.2)) {
    bool is_post = is_on_line_grid(u - 1.5, 0.9, 0.14);
    bool is_rail = (v >= 16.9 && v < 17.05) || (v >= 18.1 && v < 18.25);
    if(is_post || is_rail) set_exposure(exposure, 0.88, 0.85, 0.78);
  }
}

static void draw_house_picture(double u, double v, double* exposure) {
  double horizon_v = 14.0;
  double left_hill_v = 10.5 + 0.045 * (u - 7.0) * (u - 7.0);
  double right_hill_v = 12.0 + 0.03 * (u - 28.0) * (u - 28.0);
  double hill_v = fmin(left_hill_v, right_hill_v);
  if(v < horizon_v && v < hill_v) {
    double t = v / horizon_v;
    set_exposure(exposure, 0.3 + 0.45 * t, 0.5 + 0.35 * t, 0.92);
    double sun_distance_squared = get_distance_squared(u, v, 29.0, 4.5);
    bool is_cloud = is_inside_circle(u, v, 7.0, 4.2, 1.6) ||
                    is_inside_circle(u, v, 9.2, 3.4, 2.0) ||
                    is_inside_circle(u, v, 11.4, 4.3, 1.5) ||
                    is_inside_rectangle(u, v, 7.0, 4.2, 11.4, 5.8);
    if(sun_distance_squared < 2.4 * 2.4) {
      set_exposure(exposure, 1.0, 0.95, 0.75);
    } else if(sun_distance_squared < 3.2 * 3.2) {
      set_exposure(exposure, 0.98, 0.9, 0.72);
    } else if(is_cloud) {
      double shade = v > 5.0 ? 0.82 : 0.96;
      set_exposure(exposure, shade, shade, shade);
    } else if(is_on_bird(u, v, 5.0, 2.6, 0.7) ||
              is_on_bird(u, v, 3.6, 3.4, 0.5)) {
      set_exposure(exposure, 0.1, 0.1, 0.12);
    }
  } else if(v < horizon_v) {
    if(is_on_line_grid(u + 0.7 * v, 0.35, 0.05)) {
      set_exposure(exposure, 0.14, 0.3, 0.22);
    } else {
      set_exposure(exposure, 0.22, 0.42, 0.3);
    }
  } else if(v >= 19.0 && fabs(u - 19.0) < 1.0 + (v - 19.0) * 0.5) {
    set_exposure(exposure, 0.82, 0.72, 0.52);
  } else {
    bool is_blade = get_fraction(v / 0.5) > 0.45 &&
                    get_fraction(u / 0.11 + 0.37 * floor(v / 0.5)) < 0.22;
    if(is_blade)
      set_exposure(exposure, 0.22, 0.45, 0.14);
    else
      set_exposure(exposure, 0.35, 0.62, 0.22);
  }
  draw_tree_and_fence(u, v, exposure);
  draw_house(u, v, exposure);
}

static const double BAR_WIDTHS_MM[] = {0.25,   0.177, 0.125,  0.088,
                                       0.0625, 0.044, 0.031,  0.022,
                                       0.0156, 0.011, 0.0078, 0.0055};
#define BAR_GROUPS (sizeof BAR_WIDTHS_MM / sizeof BAR_WIDTHS_MM[0])
#define BAR_GROUP_LEFT_MM 15.0
#define BAR_GROUP_PITCH_MM 1.7
#define BARS_PER_GROUP 5

static bool is_bar(double offset_mm, double bar_mm) {
  return offset_mm >= 0 &&
         offset_mm < BARS_PER_GROUP * bar_mm &&
         ((int64_t)floor(offset_mm / bar_mm) & 1) == 0;
}

static double get_diamond_angle(double du, double dv) {
  double sum = fabs(du) + fabs(dv);
  if(sum == 0) return 0;
  if(dv >= 0) return du >= 0 ? dv / sum : 1.0 - du / sum;
  return du < 0 ? 2.0 - dv / sum : 3.0 + du / sum;
}

static void draw_bar_groups(double u, double v, double* exposure) {
  set_exposure(exposure, 0.9, 0.9, 0.9);
  double group = floor((u - BAR_GROUP_LEFT_MM) / BAR_GROUP_PITCH_MM);
  if(group < 0 || group >= (double)BAR_GROUPS) return;
  uint32_t index = (uint32_t)group;
  double left = BAR_GROUP_LEFT_MM + group * BAR_GROUP_PITCH_MM;
  double bar_mm = BAR_WIDTHS_MM[index];
  bool is_vertical_bar = v >= 1.5 && v < 5.5 && is_bar(u - left, bar_mm);
  bool is_horizontal_bar =
    u >= left && u < left + 1.3 && is_bar(v - 6.5, bar_mm);
  char label[2] = {GLYPH_CHARACTERS[index], 0};
  if(is_vertical_bar ||
     is_horizontal_bar ||
     is_text_ink(label, u, v, left + 0.3, 11.0, 0.12)) {
    set_exposure(exposure, 0.03, 0.03, 0.03);
  }
}

static void draw_target_picture(double u, double v, double* exposure) {
  set_exposure(exposure, 0.4, 0.4, 0.4);
  if(is_inside_rectangle(u, v, 1.5, 1.5, 13.5, 13.5)) {
    double cell_mm = u < 7.5 ? (v < 7.5 ? 1.5 : 0.1) : (v < 7.5 ? 0.5 : 0.02);
    double shade = is_odd_cell(u, v, cell_mm) ? 0.03 : 0.92;
    set_exposure(exposure, shade, shade, shade);
  } else if(is_inside_rectangle(u, v, 14.5, 1.0, 35.5, 13.0)) {
    draw_bar_groups(u, v, exposure);
  } else if(is_inside_circle(u, v, 7.5, 18.6, 4.2)) {
    double ring = floor(get_distance_squared(u, v, 7.5, 18.6) / 0.06);
    double shade = fmod(ring, 2.0) < 1.0 ? 0.92 : 0.03;
    set_exposure(exposure, shade, shade, shade);
  } else if(is_inside_circle(u, v, 19.5, 18.6, 4.2)) {
    double angle = get_diamond_angle(u - 19.5, v - 18.6);
    double shade = fmod(floor(angle * 9.0), 2.0) < 1.0 ? 0.92 : 0.03;
    set_exposure(exposure, shade, shade, shade);
  } else if(is_inside_rectangle(u, v, 26.0, 14.5, 35.0, 23.0)) {
    bool is_line = is_on_line_grid(u - 26.0, 0.3, 0.012) ||
                   is_on_line_grid(v - 14.5, 0.3, 0.012);
    double shade = is_line ? 0.03 : 0.9;
    set_exposure(exposure, shade, shade, shade);
  }
}

static const double STEP_EXPOSURES[] = {
  0.01, 0.0158, 0.0251, 0.0398, 0.0631, 0.1, 0.158, 0.251, 0.398, 0.631, 1.0};
#define STEPS (sizeof STEP_EXPOSURES / sizeof STEP_EXPOSURES[0])
#define STEP_LEFT_MM 1.5
#define STEP_WIDTH_MM 3.0

static const double PATCH_EXPOSURES[][CHANNELS] = {
  {0.75, 0.08, 0.06}, {0.1, 0.55, 0.12},  {0.08, 0.12, 0.7},  {0.1, 0.6, 0.75},
  {0.7, 0.12, 0.55},  {0.92, 0.82, 0.08}, {0.9, 0.45, 0.08},  {0.8, 0.58, 0.46},
  {0.45, 0.3, 0.22},  {0.38, 0.5, 0.7},   {0.33, 0.42, 0.18}, {0.35, 0.2, 0.5}};
#define PATCH_COLUMNS 6
#define PATCH_ROWS 2
#define PATCH_LEFT_MM 1.5
#define PATCH_TOP_MM 8.0
#define PATCH_PITCH_U_MM 5.6
#define PATCH_PITCH_V_MM 6.3
#define PATCH_WIDTH_MM 5.0
#define PATCH_HEIGHT_MM 5.6

static void draw_wedge_picture(double u, double v, double* exposure) {
  set_exposure(exposure, 0.18, 0.18, 0.18);
  double step = floor((u - STEP_LEFT_MM) / STEP_WIDTH_MM);
  bool is_step_column = step >= 0 && step < (double)STEPS;
  if(is_step_column && v >= 1.6 && v < 6.6) {
    double shade = is_on_line_grid(u - STEP_LEFT_MM, STEP_WIDTH_MM, 0.05)
                     ? 0.01
                     : STEP_EXPOSURES[(uint32_t)step];
    set_exposure(exposure, shade, shade, shade);
    return;
  }
  if(is_step_column && v < 1.6) {
    char label[2] = {GLYPH_CHARACTERS[(uint32_t)step], 0};
    double left = STEP_LEFT_MM + step * STEP_WIDTH_MM + 1.3;
    if(is_text_ink(label, u, v, left, 0.6, 0.12)) {
      set_exposure(exposure, 0.92, 0.92, 0.92);
    }
    return;
  }
  double column = floor((u - PATCH_LEFT_MM) / PATCH_PITCH_U_MM);
  double row = floor((v - PATCH_TOP_MM) / PATCH_PITCH_V_MM);
  double inside_u = u - PATCH_LEFT_MM - column * PATCH_PITCH_U_MM;
  double inside_v = v - PATCH_TOP_MM - row * PATCH_PITCH_V_MM;
  bool is_patch = column >= 0 &&
                  column < PATCH_COLUMNS &&
                  row >= 0 &&
                  row < PATCH_ROWS &&
                  inside_u < PATCH_WIDTH_MM &&
                  inside_v < PATCH_HEIGHT_MM;
  if(is_patch) {
    const double* patch =
      PATCH_EXPOSURES[(uint32_t)row * PATCH_COLUMNS + (uint32_t)column];
    set_exposure(exposure, patch[0], patch[1], patch[2]);
    bool is_cross = (fabs(inside_u - PATCH_WIDTH_MM / 2) < 0.015 &&
                     fabs(inside_v - PATCH_HEIGHT_MM / 2) < 0.5) ||
                    (fabs(inside_v - PATCH_HEIGHT_MM / 2) < 0.015 &&
                     fabs(inside_u - PATCH_WIDTH_MM / 2) < 0.5);
    if(is_cross) set_exposure(exposure, 0.95, 0.95, 0.95);
    return;
  }
  if(u >= 1.5 && u < 34.5 && v >= 21.0 && v < 22.6) {
    double shade = pow(10.0, -2.0 + 2.0 * (u - 1.5) / 33.0);
    set_exposure(exposure, shade, shade, shade);
  }
}

static bool is_near_segment(double u, double v, double start_u, double start_v,
                            double end_u, double end_v, double half_width_mm) {
  double along_u = end_u - start_u;
  double along_v = end_v - start_v;
  double length_squared = along_u * along_u + along_v * along_v;
  double t =
    ((u - start_u) * along_u + (v - start_v) * along_v) / length_squared;
  if(t < 0 || t > 1) return false;
  double cross = (u - start_u) * along_v - (v - start_v) * along_u;
  return cross * cross < half_width_mm * half_width_mm * length_squared;
}

static bool is_boat(double u, double v) {
  bool is_hull = v >= 16.4 &&
                 v < 17.2 &&
                 u >= 6.0 + (v - 16.4) * 0.8 &&
                 u < 11.0 - (v - 16.4) * 0.8;
  bool is_mast = fabs(u - 8.5) < 0.05 && v >= 10.6 && v < 16.4;
  bool is_sail =
    v >= 11.2 && v < 16.1 && u > 8.6 && u < 8.6 + (v - 11.2) * 0.55;
  return is_hull ||
         is_mast ||
         is_sail ||
         is_near_segment(u, v, 8.5, 10.6, 6.1, 16.4, 0.012) ||
         is_near_segment(u, v, 8.5, 10.6, 10.9, 16.4, 0.012);
}

static void draw_sunset_picture(double u, double v, double* exposure) {
  double horizon_v = 13.0;
  if(v < horizon_v) {
    double t = v / horizon_v;
    set_exposure(exposure, 0.25 + 0.75 * t, 0.12 + 0.45 * t * t,
                 0.42 - 0.22 * t);
    double sun_distance_squared = get_distance_squared(u, v, 18.0, 12.0);
    bool is_streak =
      (fabs(v - 6.0 - 0.02 * (u - 10.0)) < 0.25 && u > 3.0 && u < 16.0) ||
      (fabs(v - 8.2 + 0.03 * (u - 25.0)) < 0.18 && u > 20.0 && u < 33.0);
    if(sun_distance_squared < 3.0 * 3.0) {
      set_exposure(exposure, 1.0, 0.88, 0.55);
    } else if(is_streak) {
      set_exposure(exposure, 0.85, 0.42, 0.35);
    } else if(sun_distance_squared < 4.2 * 4.2) {
      set_exposure(exposure, 1.0, 0.7, 0.35);
    } else if(is_on_bird(u, v, 25.0, 5.0, 0.6) ||
              is_on_bird(u, v, 27.5, 6.2, 0.4)) {
      set_exposure(exposure, 0.05, 0.03, 0.05);
    }
  } else {
    double depth = v - horizon_v;
    bool is_wavelet = is_on_line_grid(
      v + 0.25 * fabs(get_fraction(u / 1.3) - 0.5), 0.35, 0.05 + 0.01 * depth);
    bool is_reflection = fabs(u - 18.0) < 1.5 + depth * 0.25 &&
                         get_fraction(depth / (0.15 + 0.04 * depth)) < 0.55;
    if(is_reflection)
      set_exposure(exposure, 1.0, 0.65, 0.3);
    else if(is_wavelet)
      set_exposure(exposure, 0.14, 0.22, 0.38);
    else
      set_exposure(exposure, 0.05, 0.1, 0.22);
  }
  if(is_boat(u, v)) set_exposure(exposure, 0.02, 0.02, 0.03);
}

static void draw_eye(double u, double v, double centre_u, double* exposure) {
  double centre_v = 10.4;
  double ring_squared = get_distance_squared(u, v, centre_u, centre_v);
  if(ring_squared >= 1.45 * 1.45 && ring_squared < 1.55 * 1.55) {
    set_exposure(exposure, 0.05, 0.05, 0.05);
  } else if(is_inside_ellipse(u, v, centre_u, centre_v, 1.05, 0.55)) {
    if(is_inside_circle(u, v, centre_u + 0.15, centre_v - 0.15, 0.08)) {
      set_exposure(exposure, 1.0, 1.0, 1.0);
    } else if(is_inside_circle(u, v, centre_u, centre_v, 0.2)) {
      set_exposure(exposure, 0.02, 0.02, 0.02);
    } else if(is_inside_circle(u, v, centre_u, centre_v, 0.45)) {
      set_exposure(exposure, 0.22, 0.42, 0.68);
    } else {
      set_exposure(exposure, 0.95, 0.95, 0.92);
    }
  } else if(fabs(v - (9.0 + 0.12 * (u - centre_u) * (u - centre_u))) < 0.11 &&
            fabs(u - centre_u) < 1.3) {
    set_exposure(exposure, 0.24, 0.14, 0.07);
  }
}

static void draw_portrait_picture(double u, double v, double* exposure) {
  double t = v / FRAME_WIDTH_ACROSS_MM;
  double stripe = is_on_line_grid(u + v, 1.2, 0.08) ? 0.12 : 0.0;
  set_exposure(exposure, 0.18 + 0.1 * t + stripe, 0.45 - 0.1 * t + stripe,
               0.5 - 0.1 * t + stripe);
  double hairline_v = 6.8 + 0.12 * (u - 18.0) * (u - 18.0);
  if(is_inside_ellipse(u, v, 18.0, 27.0, 10.5, 8.0)) {
    if(is_on_line_grid(u, 0.6, 0.06))
      set_exposure(exposure, 0.85, 0.8, 0.8);
    else
      set_exposure(exposure, 0.62, 0.12, 0.12);
  } else if(is_inside_ellipse(u, v, 18.0, 11.0, 5.0, 6.3) && v > hairline_v) {
    set_exposure(exposure, 0.86, 0.66, 0.52);
    if(is_inside_circle(u, v, 15.0, 13.0, 1.1) ||
       is_inside_circle(u, v, 21.0, 13.0, 1.1)) {
      set_exposure(exposure, 0.9, 0.58, 0.5);
    }
    double mouth_squared = get_distance_squared(u, v, 18.0, 12.4);
    if(fabs(u - 18.0) < 0.04 && v >= 10.6 && v < 13.0) {
      set_exposure(exposure, 0.65, 0.45, 0.35);
    } else if(is_inside_circle(u, v, 17.5, 13.2, 0.18) ||
              is_inside_circle(u, v, 18.5, 13.2, 0.18)) {
      set_exposure(exposure, 0.5, 0.33, 0.26);
    } else if(v > 14.0 &&
              mouth_squared >= 2.2 * 2.2 &&
              mouth_squared < 2.5 * 2.5) {
      set_exposure(exposure, 0.72, 0.22, 0.22);
    } else if(fabs(v - 10.2) < 0.05 && u >= 17.4 && u < 18.6) {
      set_exposure(exposure, 0.05, 0.05, 0.05);
    }
    draw_eye(u, v, 15.9, exposure);
    draw_eye(u, v, 20.1, exposure);
  } else if(is_inside_ellipse(u, v, 18.0, 9.6, 6.0, 6.6)) {
    if(is_on_line_grid(u + 0.2 * v, 0.09, 0.03)) {
      set_exposure(exposure, 0.42, 0.27, 0.13);
    } else {
      set_exposure(exposure, 0.24, 0.14, 0.07);
    }
  } else if(is_inside_rectangle(u, v, 15.8, 14.5, 20.2, 20.0)) {
    set_exposure(exposure, 0.75, 0.55, 0.43);
  }
}

static const char* const NANO_TEXT_LINES[] = {
  "THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG 0123456789",
  "TEXT 0.15 MM HIGH - READ IT AT 6300 PPI - A BLUR AT 2000 PPI",
  "PACK MY BOX WITH FIVE DOZEN LIQUOR JUGS - 35MM NEGATIVE",
  "SPHINX OF BLACK QUARTZ JUDGE MY VOW - 24X36 FRAME 6"};
#define NANO_TEXT_LINE_COUNT \
  (sizeof NANO_TEXT_LINES / sizeof NANO_TEXT_LINES[0])
#define NANO_TEXT_TOP_MM 15.0
#define NANO_TEXT_BOTTOM_MM 22.8
#define NANO_TEXT_PITCH_MM 0.25
#define NANO_TEXT_CELL_MM 0.03
#define RULER_ZERO_U_MM 1.0

static bool is_ruler_tick(double x_mm, double v) {
  if(v < 1.0) return false;
  if(is_on_line_grid(x_mm + 0.015, 1.0, 0.03)) return v < 3.0;
  if(is_on_line_grid(x_mm + 0.01, 0.5, 0.02)) return v < 2.4;
  if(is_on_line_grid(x_mm + 0.006, 0.1, 0.012)) return v < 1.8;
  return false;
}

static bool is_ruler_number(double x_mm, double u, double v) {
  double millimetre = floor(x_mm + 0.5);
  if(millimetre < 0 || millimetre > 18 || v < 3.3) return false;
  uint32_t whole = (uint32_t)millimetre;
  char label[3] = {0, 0, 0};
  if(whole < 10) {
    label[0] = (char)('0' + whole);
  } else {
    label[0] = '1';
    label[1] = (char)('0' + whole - 10);
  }
  double width_mm = (whole < 10 ? 1 : 2) * GLYPH_ADVANCE_COLUMNS * 0.1 - 0.1;
  return is_text_ink(label, u, v, RULER_ZERO_U_MM + millimetre - width_mm / 2,
                     3.3, 0.1);
}

static void draw_ruler_picture(double u, double v, double* exposure) {
  set_exposure(exposure, 0.88, 0.88, 0.88);
  double x_mm = u - RULER_ZERO_U_MM;
  if(is_inside_rectangle(u, v, 0.5, 0.8, 19.5, 4.6)) {
    set_exposure(exposure, 0.95, 0.92, 0.75);
    if(is_ruler_tick(x_mm, v) || is_ruler_number(x_mm, u, v)) {
      set_exposure(exposure, 0.03, 0.03, 0.03);
    }
  } else if(is_inside_rectangle(u, v, 1.0, 5.0, 5.0, 5.6)) {
    if(is_on_line_grid(x_mm, 0.02, 0.005))
      set_exposure(exposure, 0.03, 0.03, 0.03);
  } else if(is_inside_rectangle(u, v, 5.0, 5.0, 9.0, 5.6)) {
    if(is_on_line_grid(x_mm, 0.05, 0.012))
      set_exposure(exposure, 0.03, 0.03, 0.03);
  } else if(is_inside_rectangle(u, v, 1.0, 7.0, 8.0, 14.0)) {
    double shade = u - 4.5 > (v - 10.5) * 0.0875 ? 0.05 : 0.9;
    set_exposure(exposure, shade, shade, shade);
  } else if(is_inside_rectangle(u, v, 10.0, 7.0, 19.0, 14.0)) {
    double shade = 0.01 + 0.99 * (u - 10.0) / 9.0;
    set_exposure(exposure, shade, shade, shade);
  } else if(is_inside_rectangle(u, v, 0.8, NANO_TEXT_TOP_MM, 19.2,
                                NANO_TEXT_BOTTOM_MM)) {
    double line = floor((v - NANO_TEXT_TOP_MM) / NANO_TEXT_PITCH_MM);
    const char* text = NANO_TEXT_LINES[(uint32_t)line % NANO_TEXT_LINE_COUNT];
    double top = NANO_TEXT_TOP_MM + line * NANO_TEXT_PITCH_MM;
    if(is_text_ink(text, u, v, 0.8, top, NANO_TEXT_CELL_MM)) {
      set_exposure(exposure, 0.03, 0.03, 0.03);
    }
  }
}

typedef void picture_function(double u_mm, double v_mm, double* exposure);

static picture_function* const PICTURES[FRAME_COUNT] = {
  draw_house_picture,  draw_target_picture,   draw_wedge_picture,
  draw_sunset_picture, draw_portrait_picture, draw_ruler_picture};

static const char* const CAPTIONS[FRAME_COUNT] = {
  "FRAME 1 - HOUSE ON A HILL - TEST STRIP OF THE FAKE SCANNER",
  "FRAME 2 - RESOLUTION TARGET - BARS 250 TO 5.5 UM WIDE",
  "FRAME 3 - GREY STEPS AND COLOUR PATCHES",
  "FRAME 4 - SUNSET AT SEA",
  "FRAME 5 - PORTRAIT",
  "FRAME 6 - RULER IN MM"};

static void draw_frame_picture(int32_t frame_index, double u, double v,
                               double* exposure) {
  if(v >= CAPTION_TOP_MM && v < CAPTION_BOTTOM_MM) {
    bool is_ink = is_text_ink(CAPTIONS[frame_index], u, v, CAPTION_LEFT_MM,
                              CAPTION_TEXT_TOP_MM, CAPTION_CELL_MM);
    double shade = is_ink ? 0.03 : 0.92;
    set_exposure(exposure, shade, shade, shade);
    return;
  }
  PICTURES[frame_index](u, v, exposure);
}

#define PHOTO_FRAMES_VARIABLE "FTIO_FAKE_FILM_FRAMES"
#define PHOTO_FRAMES_MAGIC "VDF1"
#define PHOTO_FRAMES_MAGIC_LINEAR16 "VDF2"
#define PHOTO_FRAMES_MAGIC_BYTES 4
#define PHOTO_HEADER_WORD_BYTES 4
#define PHOTO_FILM_TAIL_ALONG_MM 2.0
#define PHOTO_BASE_PERCENTILE 0.995
#define PHOTO_MOST_SAMPLES_PER_AXIS 4
#define PHOTO_VALUES 256
#define PHOTO_LINEAR16_VALUES 65536
#define PHOTO_LINEAR16_FULL_SCALE 65535.0
#define PHOTO_DENSEST_DENSITY 3.0
#define SRGB_LINEAR_BELOW 0.04045
#define SRGB_LINEAR_SLOPE 12.92
#define SRGB_OFFSET 0.055
#define SRGB_SCALE 1.055
#define SRGB_GAMMA 2.4

typedef struct photo_frame {
  uint32_t width;
  uint32_t height;
  const uint8_t* rgb;
  double pixels_per_mm;
  double left_mm;
  double top_mm;
} photo_frame;

static photo_frame g_photos[FRAME_COUNT];
static uint32_t g_photo_count;
static uint8_t* g_photo_bytes;
static bool g_were_photos_looked_for;
static double g_transmission_by_value[PHOTO_VALUES];
static double g_densest_transmission;
static uint32_t g_photo_bytes_per_sample = 1;
static double g_mask_densities[CHANNELS] = {
  ORANGE_MASK_RED_DENSITY, ORANGE_MASK_GREEN_DENSITY, ORANGE_MASK_BLUE_DENSITY};

static uint32_t read_little_endian32_at(const uint8_t* bytes) {
  return (uint32_t)bytes[0] |
         ((uint32_t)bytes[1] << 8) |
         ((uint32_t)bytes[2] << 16) |
         ((uint32_t)bytes[3] << 24);
}

static uint8_t* read_whole_file(const char* path, size_t* size) {
  FILE* file = fopen(path, "rb");
  if(file == NULL) return NULL;
  uint8_t* bytes = NULL;
  long length = 0;
  if(fseek(file, 0, SEEK_END) == 0 &&
     (length = ftell(file)) > 0 &&
     fseek(file, 0, SEEK_SET) == 0 &&
     (bytes = malloc((size_t)length)) != NULL &&
     fread(bytes, 1, (size_t)length, file) != (size_t)length) {
    free(bytes);
    bytes = NULL;
  }
  fclose(file);
  *size = bytes != NULL ? (size_t)length : 0;
  return bytes;
}

static void prepare_transmission_table(void) {
  double densest_transmission = pow(10.0, -PHOTO_DENSEST_DENSITY);
  g_densest_transmission = densest_transmission;
  for(uint32_t value = 0; value < PHOTO_VALUES; value++) {
    double encoded = value / (double)(PHOTO_VALUES - 1);
    double linear = encoded <= SRGB_LINEAR_BELOW
                      ? encoded / SRGB_LINEAR_SLOPE
                      : pow((encoded + SRGB_OFFSET) / SRGB_SCALE, SRGB_GAMMA);
    g_transmission_by_value[value] =
      densest_transmission + linear * (1 - densest_transmission);
  }
}

static uint32_t get_photo_sample_value(const photo_frame* photo,
                                       size_t sample) {
  if(g_photo_bytes_per_sample == 1) return photo->rgb[sample];
  const uint8_t* at = photo->rgb + sample * 2;
  return (uint32_t)at[0] | ((uint32_t)at[1] << 8);
}

static double get_photo_value_transmission(uint32_t value) {
  if(g_photo_bytes_per_sample == 1) return g_transmission_by_value[value];
  double transmission = value / PHOTO_LINEAR16_FULL_SCALE;
  return transmission > g_densest_transmission ? transmission
                                               : g_densest_transmission;
}

static double get_photo_sample_transmission(const photo_frame* photo,
                                            size_t sample) {
  return get_photo_value_transmission(get_photo_sample_value(photo, sample));
}

static void place_photo_in_frame(photo_frame* photo) {
  double along_per_mm = photo->width / FRAME_LENGTH_ALONG_MM;
  double across_per_mm = photo->height / FRAME_WIDTH_ACROSS_MM;
  photo->pixels_per_mm =
    along_per_mm > across_per_mm ? along_per_mm : across_per_mm;
  photo->left_mm =
    (FRAME_LENGTH_ALONG_MM - photo->width / photo->pixels_per_mm) / 2;
  photo->top_mm =
    (FRAME_WIDTH_ACROSS_MM - photo->height / photo->pixels_per_mm) / 2;
}

static bool read_photo_frames(const uint8_t* bytes, size_t size) {
  size_t at = PHOTO_FRAMES_MAGIC_BYTES + PHOTO_HEADER_WORD_BYTES;
  if(size < at) return false;
  if(memcmp(bytes, PHOTO_FRAMES_MAGIC, PHOTO_FRAMES_MAGIC_BYTES) == 0)
    g_photo_bytes_per_sample = 1;
  else if(memcmp(bytes, PHOTO_FRAMES_MAGIC_LINEAR16,
                 PHOTO_FRAMES_MAGIC_BYTES) == 0)
    g_photo_bytes_per_sample = 2;
  else
    return false;
  uint32_t count = read_little_endian32_at(bytes + PHOTO_FRAMES_MAGIC_BYTES);
  if(count == 0 || count > FRAME_COUNT) return false;
  size_t pixels_at = at + (size_t)count * 2 * PHOTO_HEADER_WORD_BYTES;
  if(size < pixels_at) return false;
  for(uint32_t index = 0; index < count; index++) {
    photo_frame* photo = &g_photos[index];
    photo->width = read_little_endian32_at(bytes + at);
    photo->height =
      read_little_endian32_at(bytes + at + PHOTO_HEADER_WORD_BYTES);
    at += 2 * PHOTO_HEADER_WORD_BYTES;
    if(photo->width == 0 ||
       photo->height == 0 ||
       photo->height >
         SIZE_MAX / CHANNELS / g_photo_bytes_per_sample / photo->width)
      return false;
    size_t photo_bytes = (size_t)photo->width *
                         photo->height *
                         CHANNELS *
                         g_photo_bytes_per_sample;
    if(size - pixels_at < photo_bytes) return false;
    photo->rgb = bytes + pixels_at;
    pixels_at += photo_bytes;
    place_photo_in_frame(photo);
  }
  g_photo_count = count;
  return true;
}

static void measure_photo_base(void) {
  uint32_t values =
    g_photo_bytes_per_sample == 1 ? PHOTO_VALUES : PHOTO_LINEAR16_VALUES;
  uint64_t* counts_by_value =
    calloc((size_t)CHANNELS * values, sizeof *counts_by_value);
  if(counts_by_value == NULL) return;
  uint64_t pixels = 0;
  for(uint32_t index = 0; index < g_photo_count; index++) {
    const photo_frame* photo = &g_photos[index];
    size_t photo_pixels = (size_t)photo->width * photo->height;
    for(size_t pixel = 0; pixel < photo_pixels; pixel++) {
      for(uint32_t channel = 0; channel < CHANNELS; channel++) {
        uint32_t value =
          get_photo_sample_value(photo, pixel * CHANNELS + channel);
        counts_by_value[(size_t)channel * values + value]++;
      }
    }
    pixels += photo_pixels;
  }
  uint64_t below_base = (uint64_t)(pixels * PHOTO_BASE_PERCENTILE);
  for(uint32_t channel = 0; channel < CHANNELS; channel++) {
    const uint64_t* counts = counts_by_value + (size_t)channel * values;
    uint64_t seen = 0;
    uint32_t value = 0;
    while(value < values - 1 && (seen += counts[value]) < below_base) {
      value++;
    }
    double transmission = get_photo_value_transmission(value);
    if(transmission > 0) g_mask_densities[channel] = -log10(transmission);
  }
  free(counts_by_value);
}

static void load_photos_once(void) {
  if(g_were_photos_looked_for) return;
  g_were_photos_looked_for = true;
  const char* path = getenv(PHOTO_FRAMES_VARIABLE);
  if(path == NULL || *path == 0) return;
  size_t size = 0;
  g_photo_bytes = read_whole_file(path, &size);
  if(g_photo_bytes == NULL) return;
  prepare_transmission_table();
  if(read_photo_frames(g_photo_bytes, size) == false) {
    g_photo_count = 0;
    free(g_photo_bytes);
    g_photo_bytes = NULL;
    return;
  }
  measure_photo_base();
}

static int32_t get_frame_count(void) {
  return g_photo_count > 0 ? (int32_t)g_photo_count : FRAME_COUNT;
}

static double get_frame_length_mm(int32_t frame_index) {
  if(g_photo_count > 0) return FRAME_LENGTH_ALONG_MM;
  const char* short_mm = getenv(SHORT_FRAMES_VARIABLE);
  if(short_mm != NULL) return strtod(short_mm, NULL);
  return frame_index == FRAME_COUNT - 1 ? LAST_FRAME_LENGTH_ALONG_MM
                                        : FRAME_LENGTH_ALONG_MM;
}

static double get_film_end_mm(void) {
  if(g_photo_count == 0) return FILM_END_ALONG_MM;
  return FRAME_FIRST_ALONG_MM +
         (g_photo_count - 1) * FRAME_PITCH_ALONG_MM +
         FRAME_LENGTH_ALONG_MM +
         PHOTO_FILM_TAIL_ALONG_MM;
}

static double get_photo_value(const photo_frame* photo, double x, double y,
                              uint32_t channel) {
  double right = photo->width - 1.0, bottom = photo->height - 1.0;
  if(x < 0) x = 0;
  if(y < 0) y = 0;
  if(x > right) x = right;
  if(y > bottom) y = bottom;
  uint32_t left_column = (uint32_t)x, top_row = (uint32_t)y;
  uint32_t right_column =
    left_column + 1 < photo->width ? left_column + 1 : left_column;
  uint32_t bottom_row = top_row + 1 < photo->height ? top_row + 1 : top_row;
  double across = x - left_column, down = y - top_row;
  size_t width = photo->width;
  double top_left = get_photo_sample_transmission(
    photo, ((size_t)top_row * width + left_column) * CHANNELS + channel);
  double top_right = get_photo_sample_transmission(
    photo, ((size_t)top_row * width + right_column) * CHANNELS + channel);
  double bottom_left = get_photo_sample_transmission(
    photo, ((size_t)bottom_row * width + left_column) * CHANNELS + channel);
  double bottom_right = get_photo_sample_transmission(
    photo, ((size_t)bottom_row * width + right_column) * CHANNELS + channel);
  double top = top_left + (top_right - top_left) * across;
  double bottom_value = bottom_left + (bottom_right - bottom_left) * across;
  return top + (bottom_value - top) * down;
}

static bool get_photo_transmission(const photo_frame* photo, double u_mm,
                                   double v_mm, double footprint_mm,
                                   double* transmission) {
  double x = (u_mm - photo->left_mm) * photo->pixels_per_mm;
  double y = (v_mm - photo->top_mm) * photo->pixels_per_mm;
  if(x < 0 || y < 0 || x >= photo->width || y >= photo->height) return false;
  double footprint_pixels = footprint_mm * photo->pixels_per_mm;
  int32_t samples = (int32_t)ceil(footprint_pixels);
  if(samples < 1) samples = 1;
  if(samples > PHOTO_MOST_SAMPLES_PER_AXIS)
    samples = PHOTO_MOST_SAMPLES_PER_AXIS;
  set_exposure(transmission, 0, 0, 0);
  for(int32_t row = 0; row < samples; row++) {
    double sample_y =
      y + footprint_pixels * ((row + 0.5) / samples - 0.5) - 0.5;
    for(int32_t column = 0; column < samples; column++) {
      double sample_x =
        x + footprint_pixels * ((column + 0.5) / samples - 0.5) - 0.5;
      for(uint32_t channel = 0; channel < CHANNELS; channel++) {
        transmission[channel] +=
          get_photo_value(photo, sample_x, sample_y, channel);
      }
    }
  }
  for(uint32_t channel = 0; channel < CHANNELS; channel++) {
    transmission[channel] /= samples * samples;
  }
  return true;
}

typedef struct film_row_plan {
  bool is_on_film;
  int32_t frame_index;
  double frame_u_mm;
  bool is_sprocket_row;
  double sprocket_inset_mm;
  uint32_t edge_label_column_bits;
  bool is_edge_bar;
} film_row_plan;

static void plan_frame_on_row(double along_mm, film_row_plan* plan) {
  double pitch_mm = get_frame_length_mm(0) + FRAME_GAP_ALONG_MM;
  double frame = floor((along_mm - FRAME_FIRST_ALONG_MM) / pitch_mm);
  plan->frame_index = -1;
  plan->frame_u_mm = 0;
  if(frame < 0 || frame >= get_frame_count()) return;
  double start_mm = FRAME_FIRST_ALONG_MM + frame * pitch_mm;
  double length_mm = get_frame_length_mm((int32_t)frame);
  if(along_mm - start_mm >= length_mm) return;
  plan->frame_index = (int32_t)frame;
  plan->frame_u_mm = start_mm + length_mm - along_mm;
}

static void plan_sprockets_on_row(double along_mm, film_row_plan* plan) {
  double phase_mm = get_fraction((along_mm - SPROCKET_FIRST_ALONG_MM) /
                                 SPROCKET_PITCH_ALONG_MM) *
                    SPROCKET_PITCH_ALONG_MM;
  plan->is_sprocket_row = phase_mm < SPROCKET_LENGTH_ALONG_MM;
  plan->sprocket_inset_mm = 0;
  double from_middle_mm = fabs(phase_mm - SPROCKET_LENGTH_ALONG_MM / 2);
  double corner_start_mm =
    SPROCKET_LENGTH_ALONG_MM / 2 - SPROCKET_CORNER_RADIUS_MM;
  if(plan->is_sprocket_row && from_middle_mm > corner_start_mm) {
    double into_corner_mm = from_middle_mm - corner_start_mm;
    plan->sprocket_inset_mm =
      SPROCKET_CORNER_RADIUS_MM -
      sqrt(SPROCKET_CORNER_RADIUS_MM * SPROCKET_CORNER_RADIUS_MM -
           into_corner_mm * into_corner_mm);
  }
}

static void plan_edge_print_on_row(double along_mm, film_row_plan* plan) {
  plan->edge_label_column_bits = 0;
  double bar = floor(along_mm / EDGE_BAR_ALONG_MM);
  uint32_t bar_hash = (uint32_t)(int64_t)bar * EDGE_BAR_HASH_MULTIPLIER;
  plan->is_edge_bar =
    plan->frame_index >= 0 && ((bar_hash >> EDGE_BAR_HASH_SHIFT) & 1) != 0;
  double slot =
    floor((along_mm - EDGE_LABEL_FIRST_ALONG_MM) / EDGE_LABEL_PITCH_ALONG_MM);
  if(slot < 0 || slot >= EDGE_LABEL_COUNT) return;
  uint32_t slot_index = (uint32_t)slot;
  char label[EDGE_LABEL_TEXT_BYTES];
  uint32_t length = 0;
  label[length++] = GLYPH_CHARACTERS[slot_index / 2 + 1];
  if(slot_index % 2 == 1) label[length++] = 'A';
  double width_mm = length * GLYPH_ADVANCE_COLUMNS * EDGE_LABEL_CELL_MM;
  double start_mm =
    EDGE_LABEL_FIRST_ALONG_MM + slot * EDGE_LABEL_PITCH_ALONG_MM;
  double column = (start_mm + width_mm - along_mm) / EDGE_LABEL_CELL_MM;
  if(column < 0) return;
  uint32_t column_index = (uint32_t)column;
  if(column_index >= length * GLYPH_ADVANCE_COLUMNS) return;
  uint32_t glyph_column = column_index % GLYPH_ADVANCE_COLUMNS;
  if(glyph_column >= GLYPH_COLUMNS) return;
  plan->edge_label_column_bits = get_glyph_column_bits(
    label[column_index / GLYPH_ADVANCE_COLUMNS], glyph_column);
}

static void plan_film_row(double along_mm, film_row_plan* plan) {
  plan->is_on_film =
    along_mm >= FILM_START_ALONG_MM && along_mm < get_film_end_mm();
  plan_frame_on_row(along_mm, plan);
  plan_sprockets_on_row(along_mm, plan);
  plan_edge_print_on_row(along_mm, plan);
}

#define FILM_LOW_EDGE_ACROSS_MM (FILM_CENTRE_ACROSS_MM - FILM_WIDTH_MM / 2)
#define FILM_HIGH_EDGE_ACROSS_MM (FILM_CENTRE_ACROSS_MM + FILM_WIDTH_MM / 2)
#define FRAME_START_ACROSS_MM \
  (FILM_CENTRE_ACROSS_MM - FRAME_WIDTH_ACROSS_MM / 2)
#define FRAME_END_ACROSS_MM (FILM_CENTRE_ACROSS_MM + FRAME_WIDTH_ACROSS_MM / 2)
#define EDGE_LABEL_TOP_ACROSS_MM \
  (FRAME_END_ACROSS_MM + EDGE_LABEL_FROM_FRAME_MM)
#define EDGE_BARS_END_ACROSS_MM \
  (FILM_HIGH_EDGE_ACROSS_MM - EDGE_BARS_FROM_FILM_EDGE_MM)
#define EDGE_BARS_START_ACROSS_MM (EDGE_BARS_END_ACROSS_MM - EDGE_BARS_WIDTH_MM)

static bool is_in_sprocket_hole(const film_row_plan* plan, double across_mm) {
  if(plan->is_sprocket_row == false) return false;
  double low_hole_start_mm = FILM_LOW_EDGE_ACROSS_MM +
                             SPROCKET_FROM_FILM_EDGE_MM +
                             plan->sprocket_inset_mm;
  double low_hole_end_mm = FILM_LOW_EDGE_ACROSS_MM +
                           SPROCKET_FROM_FILM_EDGE_MM +
                           SPROCKET_WIDTH_ACROSS_MM -
                           plan->sprocket_inset_mm;
  double high_hole_start_mm = FILM_HIGH_EDGE_ACROSS_MM -
                              SPROCKET_FROM_FILM_EDGE_MM -
                              SPROCKET_WIDTH_ACROSS_MM +
                              plan->sprocket_inset_mm;
  double high_hole_end_mm = FILM_HIGH_EDGE_ACROSS_MM -
                            SPROCKET_FROM_FILM_EDGE_MM -
                            plan->sprocket_inset_mm;
  return (across_mm >= low_hole_start_mm && across_mm < low_hole_end_mm) ||
         (across_mm >= high_hole_start_mm && across_mm < high_hole_end_mm);
}

static bool is_open_beam(const film_row_plan* plan, double across_mm) {
  return plan->is_on_film == false ||
         across_mm < FILM_LOW_EDGE_ACROSS_MM ||
         across_mm >= FILM_HIGH_EDGE_ACROSS_MM ||
         is_in_sprocket_hole(plan, across_mm);
}

static bool is_edge_print(const film_row_plan* plan, double across_mm) {
  double label_row =
    (across_mm - EDGE_LABEL_TOP_ACROSS_MM) / EDGE_LABEL_CELL_MM;
  if(label_row >= 0 && label_row < GLYPH_ROWS) {
    return ((plan->edge_label_column_bits >> (uint32_t)label_row) & 1) != 0;
  }
  return plan->is_edge_bar &&
         across_mm >= EDGE_BARS_START_ACROSS_MM &&
         across_mm < EDGE_BARS_END_ACROSS_MM;
}

static void get_film_exposure(const film_row_plan* plan, double across_mm,
                              double* exposure) {
  set_exposure(exposure, 0, 0, 0);
  bool is_in_frame = plan->frame_index >= 0 &&
                     across_mm >= FRAME_START_ACROSS_MM &&
                     across_mm < FRAME_END_ACROSS_MM;
  if(is_in_frame) {
    draw_frame_picture(plan->frame_index, plan->frame_u_mm,
                       across_mm - FRAME_START_ACROSS_MM, exposure);
  } else if(is_edge_print(plan, across_mm)) {
    set_exposure(exposure, EDGE_PRINT_EXPOSURE, EDGE_PRINT_EXPOSURE,
                 EDGE_PRINT_EXPOSURE);
  }
}

static uint16_t g_counts_by_exposure[CHANNELS][EXPOSURE_LEVELS];
static bool g_is_counts_table_ready;

static double get_negative_density(uint32_t channel, double exposure) {
  double kept = exposure > DARKEST_EXPOSURE ? exposure : DARKEST_EXPOSURE;
  return g_mask_densities[channel] +
         NEGATIVE_GAMMA * (log10(kept) - log10(DARKEST_EXPOSURE));
}

static void prepare_counts_table(void) {
  if(g_is_counts_table_ready) return;
  for(uint32_t channel = 0; channel < CHANNELS; channel++) {
    for(uint32_t level = 0; level < EXPOSURE_LEVELS; level++) {
      double exposure = level / (double)(EXPOSURE_LEVELS - 1);
      double density = get_negative_density(channel, exposure);
      double counts =
        DARK_COUNTS + pow(10.0, -density) * (WHITE_COUNTS - DARK_COUNTS);
      g_counts_by_exposure[channel][level] = (uint16_t)(counts + 0.5);
    }
  }
  g_is_counts_table_ready = true;
}

static uint16_t get_counts(uint32_t channel, double exposure) {
  double level = exposure * (EXPOSURE_LEVELS - 1) + 0.5;
  if(!(level > 0)) level = 0;
  if(level > EXPOSURE_LEVELS - 1) level = EXPOSURE_LEVELS - 1;
  return g_counts_by_exposure[channel][(uint32_t)level];
}

typedef struct film_rows {
  uint32_t pixels;
  int32_t row_spacing_lines;
  int32_t ring_rows;
  double mm_per_line;
  double* across_mm_by_pixel;
  uint16_t* ring_counts;
  int64_t* ring_row_lines;
} film_rows;

static film_rows g_film_rows;

static void free_film_rows(void) {
  free(g_film_rows.across_mm_by_pixel);
  free(g_film_rows.ring_counts);
  free(g_film_rows.ring_row_lines);
  memset(&g_film_rows, 0, sizeof g_film_rows);
}

static double get_across_mm_of_pixel(uint32_t pixel) {
  double binned_pixel_centre_ccd_pixels = (g_film_window.bin - 1) / 2.0;
  double ccd_pixel = ft_get_ccd_pixel_from_output(g_film_window.first_pixel,
                                                  pixel, g_film_window.bin) +
                     binned_pixel_centre_ccd_pixels;
  return ft_get_across_mm_from_ccd_pixel(
    ccd_pixel, g_film_window.ppi * g_film_window.bin, get_ccd_centre_pixel());
}

static bool prepare_film_rows(uint32_t pixels) {
  if(g_is_film_window_new == false && pixels == g_film_rows.pixels) return true;
  free_film_rows();
  prepare_glyphs();
  load_photos_once();
  prepare_counts_table();
  int32_t spacing =
    FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / (int32_t)g_film_window.bin;
  int32_t ring_rows = 2 * spacing + 1;
  g_film_rows.across_mm_by_pixel =
    malloc((size_t)pixels * sizeof *g_film_rows.across_mm_by_pixel);
  g_film_rows.ring_counts = malloc(
    (size_t)ring_rows * pixels * CHANNELS * sizeof *g_film_rows.ring_counts);
  g_film_rows.ring_row_lines =
    malloc((size_t)ring_rows * sizeof *g_film_rows.ring_row_lines);
  if(g_film_rows.across_mm_by_pixel == NULL ||
     g_film_rows.ring_counts == NULL ||
     g_film_rows.ring_row_lines == NULL) {
    free_film_rows();
    return false;
  }
  for(uint32_t pixel = 0; pixel < pixels; pixel++) {
    g_film_rows.across_mm_by_pixel[pixel] = get_across_mm_of_pixel(pixel);
  }
  for(int32_t row = 0; row < ring_rows; row++) {
    g_film_rows.ring_row_lines[row] = INT64_MIN;
  }
  g_film_rows.pixels = pixels;
  g_film_rows.row_spacing_lines = spacing;
  g_film_rows.ring_rows = ring_rows;
  g_film_rows.mm_per_line = MM_PER_INCH / g_film_window.ppi;
  g_is_film_window_new = false;
  return true;
}

static bool get_photo_counts(const film_row_plan* plan, double across_mm,
                             uint16_t* counts) {
  if(g_photo_count == 0 ||
     plan->frame_index < 0 ||
     across_mm < FRAME_START_ACROSS_MM ||
     across_mm >= FRAME_END_ACROSS_MM)
    return false;
  double transmission[CHANNELS];
  bool is_on_photo = get_photo_transmission(
    &g_photos[plan->frame_index], plan->frame_u_mm,
    across_mm - FRAME_START_ACROSS_MM, g_film_rows.mm_per_line, transmission);
  for(uint32_t channel = 0; channel < CHANNELS; channel++) {
    counts[channel] =
      is_on_photo
        ? (uint16_t)(DARK_COUNTS +
                     transmission[channel] * (WHITE_COUNTS - DARK_COUNTS) +
                     0.5)
        : get_counts(channel, 0);
  }
  return true;
}

static void draw_film_row(int64_t line, uint16_t* counts) {
  double along_mm =
    (double)(g_film_window.first_line + line) * g_film_rows.mm_per_line;
  film_row_plan plan;
  plan_film_row(along_mm, &plan);
  for(uint32_t pixel = 0; pixel < g_film_rows.pixels; pixel++) {
    double across_mm = g_film_rows.across_mm_by_pixel[pixel];
    uint16_t* pixel_counts = counts + (size_t)pixel * CHANNELS;
    if(is_open_beam(&plan, across_mm)) {
      for(uint32_t channel = 0; channel < CHANNELS; channel++) {
        pixel_counts[channel] = WHITE_COUNTS;
      }
      continue;
    }
    if(get_photo_counts(&plan, across_mm, pixel_counts)) continue;
    double exposure[CHANNELS];
    get_film_exposure(&plan, across_mm, exposure);
    for(uint32_t channel = 0; channel < CHANNELS; channel++) {
      pixel_counts[channel] = get_counts(channel, exposure[channel]);
    }
  }
}

static const uint16_t* get_film_row(int64_t line) {
  int64_t ring_rows = g_film_rows.ring_rows;
  int64_t row = ((line % ring_rows) + ring_rows) % ring_rows;
  uint16_t* counts =
    g_film_rows.ring_counts + (size_t)row * g_film_rows.pixels * CHANNELS;
  if(g_film_rows.ring_row_lines[row] != line) {
    draw_film_row(line, counts);
    g_film_rows.ring_row_lines[row] = line;
  }
  return counts;
}

static void write_little_endian16(uint8_t* bytes, uint16_t value) {
  bytes[0] = (uint8_t)(value & 0xff);
  bytes[1] = (uint8_t)(value >> 8);
}

static uint16_t read_little_endian16(const uint8_t* bytes) {
  return (uint16_t)(bytes[0] | (bytes[1] << 8));
}

static void blur_the_line(uint8_t* buf, uint32_t pixels) {
  int64_t radius = g_blur_pixels;
  size_t values = (size_t)pixels * CHANNELS;
  uint16_t* sharp = radius > 0 ? malloc(values * sizeof *sharp) : NULL;
  if(sharp == NULL) return;
  for(size_t at = 0; at < values; at++) {
    sharp[at] = read_little_endian16(buf + at * 2);
  }
  for(int64_t pixel = 0; pixel < (int64_t)pixels; pixel++) {
    int64_t from = pixel - radius < 0 ? 0 : pixel - radius;
    int64_t to =
      pixel + radius >= (int64_t)pixels ? (int64_t)pixels - 1 : pixel + radius;
    for(uint32_t channel = 0; channel < CHANNELS; channel++) {
      uint32_t sum = 0;
      for(int64_t near = from; near <= to; near++) {
        sum += sharp[(size_t)near * CHANNELS + channel];
      }
      write_little_endian16(buf + ((size_t)pixel * CHANNELS + channel) * 2,
                            (uint16_t)(sum / (uint32_t)(to - from + 1)));
    }
  }
  free(sharp);
}

static void draw_film_line(uint8_t* buf, uint16_t len) {
  long k = take_image_line_index();
  if(k < g_holder_lead_lines) {
    draw_holder_lead_line(buf, len, k);
    return;
  }
  uint32_t pixels = len / BYTES_PER_PIXEL;
  fill_little_endian_counts(buf, len, WHITE_COUNTS);
  if(pixels == 0 || prepare_film_rows(pixels) == false) return;
  int64_t line = k - g_holder_lead_lines;
  int64_t spacing = g_film_rows.row_spacing_lines;
  const uint16_t* red_row = get_film_row(line - spacing);
  const uint16_t* green_row = get_film_row(line);
  const uint16_t* blue_row = get_film_row(line + spacing);
  for(uint32_t pixel = 0; pixel < pixels; pixel++) {
    uint8_t* bytes = buf + (size_t)pixel * BYTES_PER_PIXEL;
    size_t at = (size_t)pixel * CHANNELS;
    write_little_endian16(bytes, red_row[at]);
    write_little_endian16(bytes + 2, green_row[at + 1]);
    write_little_endian16(bytes + 4, blue_row[at + 2]);
  }
  blur_the_line(buf, pixels);
}

static bool is_film_mode(const char* wanted) {
  const char* mode = getenv(FILM_MODE_VARIABLE);
  return mode != NULL && strcmp(mode, wanted) == 0;
}

static bool is_film_strip_mode(void) {
  static int32_t is_strip_or_minus_one_when_unread = -1;
  if(is_strip_or_minus_one_when_unread < 0) {
    is_strip_or_minus_one_when_unread = is_film_mode(FILM_MODE_STRIP);
  }
  return is_strip_or_minus_one_when_unread == 1;
}

static double g_marks_across_mm[FILM_MARKS_MOST];
static uint32_t g_mark_count;

static bool is_film_marks_mode(void) {
  static int32_t is_marks_or_minus_one_when_unread = -1;
  if(is_marks_or_minus_one_when_unread >= 0) {
    return is_marks_or_minus_one_when_unread == 1;
  }
  is_marks_or_minus_one_when_unread = is_film_mode(FILM_MODE_MARKS);
  const char* marks = getenv(FILM_MARKS_VARIABLE);
  while(marks != NULL && *marks != 0 && g_mark_count < FILM_MARKS_MOST) {
    char* after = NULL;
    double across_mm = strtod(marks, &after);
    if(after == marks) break;
    g_marks_across_mm[g_mark_count++] = across_mm;
    marks = *after == ',' ? after + 1 : after;
  }
  return is_marks_or_minus_one_when_unread == 1;
}

static bool is_on_a_mark(double across_mm) {
  for(uint32_t index = 0; index < g_mark_count; index++) {
    if(fabs(across_mm - g_marks_across_mm[index]) < FILM_MARK_WIDTH_MM / 2) {
      return true;
    }
  }
  return false;
}

static void draw_marks_line(uint8_t* buf, uint16_t len) {
  long k = take_image_line_index();
  if(k < g_holder_lead_lines) {
    draw_holder_lead_line(buf, len, k);
    return;
  }
  fill_little_endian_counts(buf, len, WHITE_COUNTS);
  uint32_t pixels = len / BYTES_PER_PIXEL;
  for(uint32_t pixel = 0; pixel < pixels; pixel++) {
    if(is_on_a_mark(get_across_mm_of_pixel(pixel)) == false) continue;
    uint8_t* bytes = buf + (size_t)pixel * BYTES_PER_PIXEL;
    for(uint32_t channel = 0; channel < CHANNELS; channel++) {
      write_little_endian16(bytes + channel * 2, DARK_COUNTS);
    }
  }
}

#define DARK_NOISE_VARIABLE "FTIO_FAKE_DARK_NOISE"
#define DARK_NOISE_STEPS 5
#define DARK_NOISE_MIDDLE 2

#define FLICKERING_CCD_PIXEL_VARIABLE "FTIO_FAKE_FLICKERING_CCD_PIXEL"
#define CCD_PIXEL_AT_WINDOW_X_0 143
#define FLICKER_COUNTS 60
#define FLICKER_HALF_PERIOD_LINES 6

static void flicker_in_green(uint8_t* buf, uint16_t len) {
  static uint32_t lines_filled;
  const char* flickering = getenv(FLICKERING_CCD_PIXEL_VARIABLE);
  if(flickering == NULL) return;
  int64_t pixel = strtol(flickering, NULL, 10) -
                  CCD_PIXEL_AT_WINDOW_X_0 -
                  (int64_t)g_film_window.first_pixel;
  bool is_high = lines_filled++ / FLICKER_HALF_PERIOD_LINES % 2 == 0;
  if(is_high == false ||
     g_film_window.bin != 1 ||
     pixel < 0 ||
     (pixel + 1) * BYTES_PER_PIXEL > len) {
    return;
  }
  write_little_endian16(buf + pixel * BYTES_PER_PIXEL + 2,
                        DARK_COUNTS + FLICKER_COUNTS);
}

static void fill_dark_line(uint8_t* buf, uint16_t len) {
  static uint32_t lines_filled;
  if(getenv(DARK_NOISE_VARIABLE) == NULL) {
    fill_little_endian_counts(buf, len, DARK_COUNTS);
    flicker_in_green(buf, len);
    return;
  }
  for(uint16_t at = 0; at + 1 < len; at += 2) {
    uint32_t pixel = at / BYTES_PER_PIXEL;
    unsigned counts = DARK_COUNTS -
                      DARK_NOISE_MIDDLE +
                      (pixel * 3 + lines_filled) % DARK_NOISE_STEPS;
    buf[at] = (uint8_t)(counts & 0xff);
    buf[at + 1] = (uint8_t)(counts >> 8);
  }
  lines_filled++;
  flicker_in_green(buf, len);
}

static void fill_full_line(flood_kind kind, uint8_t* buf, uint16_t len) {
  switch(kind) {
    case FLOOD_DARK:
      fill_dark_line(buf, len);
      break;
    case FLOOD_WHITE:
      fill_little_endian_counts(buf, len, WHITE_COUNTS);
      break;
    case FLOOD_IMAGE:
      copy_image_line_wrapping(buf, len);
      break;
  }
}

static void fill_film_strip_line(flood_kind kind, uint8_t* buf, uint16_t len) {
  if(kind == FLOOD_IMAGE)
    draw_film_line(buf, len);
  else
    fill_full_line(kind, buf, len);
}

static void fill_film_marks_line(flood_kind kind, uint8_t* buf, uint16_t len) {
  if(kind == FLOOD_IMAGE)
    draw_marks_line(buf, len);
  else
    fill_full_line(kind, buf, len);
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
  if(p != NULL && strncmp(p, "micro", 5) == 0) {
    run_the_pending_write_unless_this_command_came_too_soon();
  }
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

static bool is_the_lead_read_error_due(void) {
  const char* text = getenv("FTIO_FAKE_READ_ERROR_AT_LEAD_LINE");
  if(!text || !*text || g_has_the_lead_read_failed) return false;
  if(g_image_lines_since_set_window != strtol(text, NULL, 10)) return false;
  g_has_the_lead_read_failed = 1;
  return true;
}

static void sleep_for_a_lead_line(void) {
  const char* text = getenv("FTIO_FAKE_LEAD_LINE_MS");
  if(!text || !*text) return;
  long ms = strtol(text, NULL, 10);
  struct timespec pause = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&pause, NULL);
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
  if(q->full_line_kind == FLOOD_IMAGE && g_are_ring_lines_stale) {
    memset(q->buf, STALE_BYTE, q->blklen);
    *received_bytes = q->blklen;
    return IO_READ_FULL;
  }
  if(q->full_line_kind == FLOOD_IMAGE &&
     filled_ring_line_before_image(q->buf, q->blklen)) {
    *received_bytes = q->blklen;
    return IO_READ_FULL;
  }
  bool is_lead_line = q->full_line_kind == FLOOD_IMAGE &&
                      g_image_lines_since_set_window < g_holder_lead_lines;
  if(is_lead_line && is_the_lead_read_error_due()) return IO_READ_ERROR;
  if(is_lead_line) sleep_for_a_lead_line();
  if(is_film_strip_mode()) {
    fill_film_strip_line(q->full_line_kind, q->buf, q->blklen);
    *received_bytes = q->blklen;
    return IO_READ_FULL;
  }
  if(is_film_marks_mode()) {
    fill_film_marks_line(q->full_line_kind, q->buf, q->blklen);
    *received_bytes = q->blklen;
    return IO_READ_FULL;
  }
  if(load_image_file_once()) {
    fill_full_line(q->full_line_kind, q->buf, q->blklen);
    *received_bytes = q->blklen;
    return IO_READ_FULL;
  }
  if(q->full_line_kind == FLOOD_IMAGE) take_image_line_index();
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
