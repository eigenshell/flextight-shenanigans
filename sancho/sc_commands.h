/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_COMMANDS_H
#define SC_COMMANDS_H

#include <stdint.h>

/* The scanner's basic commands, each one CDB to the open scanner
 * (g_scanner, see ftio.h). Every function returns what scsi_send_command
 * returned: the bytes moved, or a negative ftio code (scsi_error_text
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
 * SCSI_SHORT_REPLY, never "idle". */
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

/* 0xdb ScanStop with no data phase (a dummy buffer: scsiscan rejects a
 * NULL carrier). */
int32_t sc_scan_stop_no_data(void);
/* 0xdb ScanStop with a 2-byte data-in, the fallback. */
int32_t sc_scan_stop_data_in(void);

#endif
