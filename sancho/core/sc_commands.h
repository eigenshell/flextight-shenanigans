/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_COMMANDS_H
#define SC_COMMANDS_H

#include <stdint.h>

#define SC_COMMAND_TIMEOUT_MS 5000
#define SC_INQUIRY_LENGTH 96
#define SC_SET_WINDOW_DESCRIPTOR_BYTES 84

int32_t sc_send_inquiry(uint8_t response_zeroed_first[SC_INQUIRY_LENGTH]);

int32_t sc_poll_scanner_ready(void);

const char* sc_name_scanner_ready_status(uint32_t status);

int32_t sc_exchange_set_window(
  uint8_t descriptor_overlaid_with_status[SC_SET_WINDOW_DESCRIPTOR_BYTES]);

/* Sends one descriptor template verbatim (a copy: the scanner overlays
 * status into it, the template stays unchanged). */
int32_t sc_send_window(const uint8_t* template_descriptor);

typedef struct sc_read_buffer_page {
  uint8_t segment_high_byte;
  uint32_t offset;
  uint16_t length;
  const char* name;
} sc_read_buffer_page;

#define SC_FLEXCOLOR_PAGE_BURST_COUNT 5
extern const sc_read_buffer_page
  sc_flexcolor_page_burst[SC_FLEXCOLOR_PAGE_BURST_COUNT];

int32_t sc_read_page(const sc_read_buffer_page* page,
                     uint8_t* page_length_bytes_zeroed_first);

#define SC_FAULTY_PIXELS_LENGTH 0x13e

int32_t sc_read_faulty_pixels(uint8_t buffer[SC_FAULTY_PIXELS_LENGTH]);

#endif
