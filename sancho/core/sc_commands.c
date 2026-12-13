/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_commands.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "io_scsi.h"
#include "sancho.h"

static const uint8_t CDB_INQUIRY[6] = {0x12, 0, 0, 0, 0x60, 0};
static const uint8_t CDB_POLL[6] = {0xdf, 0, 0, 0, 0x02, 0};
static const uint8_t CDB_WIN[10] = {0x24, 0, 0, 0, 0, 0, 0, 0x54, 0, 0};
static const uint8_t CDB_READ_BUFFER[10] = {0x3c, 0, 0, 0, 0, 0, 0, 0, 0, 0};
#define READ_BUFFER_SEGMENT_HIGH_BYTE_AT 2
#define READ_BUFFER_OFFSET_BE24_AT 3
#define READ_BUFFER_LENGTH_BE16_AT 7
#define FAULTY_PIXELS_SEGMENT_HIGH_BYTE 0xe0
#define FAULTY_PIXELS_OFFSET 0x000400
#define LOADER_COMMAND_WRITE 0x01
#define WRITE_HEADER_PORT_BE16_AT 1
#define WRITE_HEADER_FLAGS_AT 9
#define WRITE_FLAGS_IO_PORT_KEPT 0x05
#define WRITE_HEADER_BYTES 10
#define LINE_PERIOD_PORT 0x342
#define LINE_PERIOD_WRITE_SETTLE_MS_AS_MAINT_IO 3000
#define WRITE_BUFFER_OPCODE 0x3b
#define WRITE_BUFFER_MODE_VENDOR_SPECIFIC 0x01
#define WRITE_BUFFER_LENGTH_LOW_BYTE_AT 8

static int32_t read_big_endian16(const uint8_t bytes[2]) {
  return (bytes[0] << 8) | bytes[1];
}

static void write_big_endian16(uint8_t* at, uint16_t value) {
  at[0] = (uint8_t)(value >> 8);
  at[1] = (uint8_t)(value & 0xff);
}

static void write_big_endian24(uint8_t* at, uint32_t value) {
  at[0] = (uint8_t)(value >> 16);
  at[1] = (uint8_t)(value >> 8);
  at[2] = (uint8_t)(value & 0xff);
}

const sc_read_buffer_page
  sc_flexcolor_page_burst[SC_FLEXCOLOR_PAGE_BURST_COUNT] = {
    {SC_FACTORY_PAGE_SEGMENT_HIGH_BYTE, 0x000000, 0x0042, "descriptor page"},
    {SC_FACTORY_PAGE_SEGMENT_HIGH_BYTE, SC_SCANNER_ID_FLASH_OFFSET,
     SC_SCANNER_ID_LENGTH, "descriptor tail"},
    {0xe0, 0x000400, 0x0016, "FaulPixs header"},
    {0xe0, 0x000400, 0x013e, "FaulPixs table"},
    {0xe0, 0x000000, 0x0400, "buffer e0/400"},
};

int32_t sc_send_inquiry(io_scanner_handle scanner,
                        uint8_t response_zeroed_first[SC_INQUIRY_LENGTH]) {
  memset(response_zeroed_first, 0, SC_INQUIRY_LENGTH);
  return io_send_command(scanner, CDB_INQUIRY, 6, IO_FROM_DEVICE,
                         response_zeroed_first, SC_INQUIRY_LENGTH,
                         SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_poll_scanner_ready(io_scanner_handle scanner) {
  uint8_t status[2];
  memset(status, 0, sizeof status);
  int32_t response =
    io_send_command(scanner, CDB_POLL, 6, IO_FROM_DEVICE, status, sizeof status,
                    SC_COMMAND_TIMEOUT_MS);
  if(response < 0) return response;
  bool is_short_reply = response != (int32_t)sizeof status;
  if(is_short_reply) return IO_SHORT_REPLY_FOUND_BY_CALLER;
  return read_big_endian16(status);
}

const char* sc_name_scanner_ready_status(uint32_t status) {
  switch(status) {
    case 0x0000:
      return "idle";
    case 0x0400:
      return "busy";
    case 0x1060:
      return "DATA READY";
    case 0x9299:
      return "monitor-live";
    case 0x0800:
      return "pending (7639)";
    case 0x0500:
      return "move ack";
    case 0x4894:
      return "settling";
    case 0xbb12:
      return "position done";
    case 0x38c9:
      return "upload commit";
    case 0x9000:
      return "scan armed";
    default:
      return "?";
  }
}

static uint8_t* drop_const_a_data_out_is_only_read(const uint8_t* bytes) {
  return (uint8_t*)bytes;
}

int32_t sc_send_window(
  io_scanner_handle scanner,
  const uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES]) {
  return io_send_command(scanner, CDB_WIN, 10, IO_TO_DEVICE,
                         drop_const_a_data_out_is_only_read(descriptor),
                         SC_SET_WINDOW_DESCRIPTOR_BYTES, SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_write_and_let_the_main_loop_run_it(
  io_scanner_handle scanner, const uint8_t write_buffer_command[10],
  const uint8_t* packet, uint32_t packet_length_bytes, uint32_t timeout_ms,
  uint32_t settle_ms) {
  int32_t response =
    io_send_command(scanner, write_buffer_command, 10, IO_TO_DEVICE,
                    drop_const_a_data_out_is_only_read(packet),
                    packet_length_bytes, timeout_ms);
  if(response < 0) return response;
  io_sleep_ms(settle_ms);
  return response;
}

int32_t sc_write_line_period_byte(io_scanner_handle scanner,
                                  uint8_t line_period_byte) {
  uint8_t packet[WRITE_HEADER_BYTES + 1];
  memset(packet, 0, sizeof packet);
  packet[0] = LOADER_COMMAND_WRITE;
  write_big_endian16(packet + WRITE_HEADER_PORT_BE16_AT, LINE_PERIOD_PORT);
  packet[WRITE_HEADER_FLAGS_AT] = WRITE_FLAGS_IO_PORT_KEPT;
  packet[WRITE_HEADER_BYTES] = line_period_byte;
  uint8_t command[10];
  memset(command, 0, sizeof command);
  command[0] = WRITE_BUFFER_OPCODE;
  command[1] = WRITE_BUFFER_MODE_VENDOR_SPECIFIC;
  command[WRITE_BUFFER_LENGTH_LOW_BYTE_AT] = sizeof packet;
  return sc_write_and_let_the_main_loop_run_it(
    scanner, command, packet, sizeof packet, SC_COMMAND_TIMEOUT_MS,
    LINE_PERIOD_WRITE_SETTLE_MS_AS_MAINT_IO);
}

int32_t sc_read_page(io_scanner_handle scanner, const sc_read_buffer_page* page,
                     uint8_t* page_length_bytes_zeroed_first) {
  uint8_t cdb[10];
  memcpy(cdb, CDB_READ_BUFFER, sizeof cdb);
  cdb[READ_BUFFER_SEGMENT_HIGH_BYTE_AT] = page->segment_high_byte;
  write_big_endian24(cdb + READ_BUFFER_OFFSET_BE24_AT, page->offset);
  write_big_endian16(cdb + READ_BUFFER_LENGTH_BE16_AT, page->length);
  memset(page_length_bytes_zeroed_first, 0, page->length);
  return io_send_command(scanner, cdb, 10, IO_FROM_DEVICE,
                         page_length_bytes_zeroed_first, page->length,
                         SC_COMMAND_TIMEOUT_MS);
}

static const sc_read_buffer_page faulty_pixels_page = {
  FAULTY_PIXELS_SEGMENT_HIGH_BYTE, FAULTY_PIXELS_OFFSET,
  SC_FAULTY_PIXELS_LENGTH, "FaulPixs table"};

int32_t sc_read_faulty_pixels(io_scanner_handle scanner,
                              uint8_t buffer[SC_FAULTY_PIXELS_LENGTH]) {
  return sc_read_page(scanner, &faulty_pixels_page, buffer);
}
