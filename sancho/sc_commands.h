/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_COMMANDS_H
#define SC_COMMANDS_H

#include <stdint.h>

/* The scanner's basic commands, each one CDB to the open scanner
 * (g_io_scanner, see io_scsi.h). Every function returns what io_send_command
 * returned: the bytes moved, or a negative io_result (io_error_text
 * says what it means). Nothing here prints. */

/* how long one basic command may take */
#define SC_COMMAND_TIMEOUT_MS 5000
/* bytes asked for in INQUIRY */
#define SC_INQUIRY_LENGTH 96
/* a SetWindow descriptor */
#define SC_WINDOW_LENGTH 84

/* INQUIRY ("who are you?") into response (zeroed first). */
int32_t sc_inquiry(uint8_t response[SC_INQUIRY_LENGTH]);

/* One ScannerReady poll: the 16-bit status (big-endian on the wire), or
 * a negative transport code. On POSIX a short reply is
 * IO_SHORT_REPLY, never "idle". */
int32_t sc_poll_once(void);

/* The name of a ScannerReady status ("idle", "busy", ...; "?" when
 * unknown). */
const char* sc_poll_name(uint32_t status);

/* One SetWindow exchange: sends descriptor; the scanner overlays its
 * status into the same buffer. */
int32_t sc_window_exchange(uint8_t descriptor[SC_WINDOW_LENGTH]);

/* Sends one descriptor template verbatim (a copy: the scanner overlays
 * status into it, the template stays unchanged). */
int32_t sc_send_window(const uint8_t* template_descriptor);

/* One of FlexColor's standard READ BUFFER pages. */
typedef struct sc_page {
  /* memory segment's high byte (d8 = D800, e0 = E000) */
  uint8_t id;
  /* offset inside the segment */
  uint32_t offset;
  /* bytes to read */
  uint16_t length;
  /* what lives there */
  const char* name;
} sc_page;

/* FlexColor's page burst, in its order */
#define SC_STANDARD_PAGE_COUNT 5
extern const sc_page sc_standard_pages[SC_STANDARD_PAGE_COUNT];

/* Reads page into buffer (zeroed first; at least page->length bytes). */
int32_t sc_read_page(const sc_page* page, uint8_t* buffer);

/* bytes in the Faul Pixs table (E000:0400) */
#define SC_FAULTY_PIXELS_LENGTH 0x13e

/* Reads the Faul Pixs table (the defective CCD pixels, E000:0400; the
 * "FaulPixs table" page) into buffer (zeroed first). */
int32_t sc_read_faulty_pixels(uint8_t buffer[SC_FAULTY_PIXELS_LENGTH]);

/* One READ(10) of image data: up to block_length bytes into buffer
 * (left as it is: only the bytes moved are the scanner's). */
int32_t sc_read_block(uint8_t* buffer, uint16_t block_length);

/* GET WINDOW (0x25, handler 3000:22ee) into descriptor (zeroed first):
 * the scanner's window buffer, with the live CCD (8ed8) and lens (8ee0)
 * positions big-endian at @56 / @60. */
int32_t sc_get_window(uint8_t descriptor[SC_WINDOW_LENGTH]);

/* 0xdb ScanStop with no data phase (a dummy buffer: scsiscan rejects a
 * NULL carrier). */
int32_t sc_scan_stop_no_data(void);
/* 0xdb ScanStop with a 2-byte data-in, the fallback. */
int32_t sc_scan_stop_data_in(void);

#endif
