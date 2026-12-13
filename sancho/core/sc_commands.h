/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_COMMANDS_H
#define SC_COMMANDS_H

#include <stdint.h>

#include "ft_line_period.h"
#include "io_scsi.h"

#define SC_COMMAND_TIMEOUT_MS 5000
#define SC_INQUIRY_LENGTH 96
#define SC_SET_WINDOW_DESCRIPTOR_BYTES 84

int32_t sc_send_inquiry(io_scanner_handle scanner,
                        uint8_t response_zeroed_first[SC_INQUIRY_LENGTH]);

int32_t sc_poll_scanner_ready(io_scanner_handle scanner);

const char* sc_name_scanner_ready_status(uint32_t status);

int32_t sc_send_window(
  io_scanner_handle scanner,
  const uint8_t descriptor[SC_SET_WINDOW_DESCRIPTOR_BYTES]);

int32_t sc_write_and_let_the_main_loop_run_it(
  io_scanner_handle scanner, const uint8_t write_buffer_command[10],
  const uint8_t* packet, uint32_t packet_length_bytes, uint32_t timeout_ms,
  uint32_t settle_ms);

#define SC_LINE_PERIOD_BYTE_STOCK FT_LINE_PERIOD_BYTE_STOCK

int32_t sc_write_line_period_byte(io_scanner_handle scanner,
                                  uint8_t line_period_byte);

typedef struct sc_read_buffer_page {
  uint8_t segment_high_byte;
  uint32_t offset;
  uint16_t length;
  const char* name;
} sc_read_buffer_page;

#define SC_FACTORY_PAGE_SEGMENT_HIGH_BYTE 0xd8
#define SC_SCANNER_ID_FLASH_OFFSET 0x37

#define SC_FLEXCOLOR_PAGE_BURST_COUNT 5
extern const sc_read_buffer_page
  sc_flexcolor_page_burst[SC_FLEXCOLOR_PAGE_BURST_COUNT];

int32_t sc_read_page(io_scanner_handle scanner, const sc_read_buffer_page* page,
                     uint8_t* page_length_bytes_zeroed_first);

#define SC_FAULTY_PIXELS_LENGTH 0x13e

int32_t sc_read_faulty_pixels(io_scanner_handle scanner,
                              uint8_t buffer[SC_FAULTY_PIXELS_LENGTH]);

#endif
