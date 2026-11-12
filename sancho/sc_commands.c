/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_commands.h"

#include <stdint.h>
#include <string.h>

#include "../ftio/ftio.h"
#include "sc_internal.h"

static const uint8_t CDB_INQUIRY[6] = {0x12, 0, 0, 0, 0x60, 0};
static const uint8_t CDB_POLL[6] = {0xdf, 0, 0, 0, 0x02, 0};
static const uint8_t CDB_WIN[10] = {0x24, 0, 0, 0, 0, 0, 0, 0x54, 0, 0};
const uint8_t CDB_GRAB[10] = {0x28, 0, 0, 0, 0x28, 0, 0, 0, 0, 0};
static const uint8_t CDB_PAGE[10] = {0x3c, 0, 0, 0, 0, 0, 0, 0, 0, 0};
/* kHwiScanStop */
static const uint8_t CDB_SCANSTOP[6] = {0xdb, 0, 0, 0, 0, 0};

/* CDB: 3c 00 SS SS OO OO LL LL LL 00. The microcode treats READ BUFFER
 * as a memory read: segment @2, offset @4 (16-bit big-endian each),
 * 24-bit big-endian length @6. So "buffer e0, offset 0x400" is memory
 * E000:0400 (Faul Pixs, boot flash) and d8 is D800:xxxx. The id/off
 * fields below encode the same bytes; see cmd_maint for raw peeks. */
const sc_page sc_standard_pages[SC_STANDARD_PAGE_COUNT] = {
  {0xd8, 0x000000, 0x0042, "descriptor page"},
  {0xd8, 0x000037, 0x000a, "descriptor tail"},
  {0xe0, 0x000400, 0x0016, "FaulPixs header"},
  {0xe0, 0x000400, 0x013e, "FaulPixs table"},
  {0xe0, 0x000000, 0x0400, "buffer e0/400"},
};

int32_t sc_inquiry(uint8_t response[SC_INQUIRY_LENGTH]) {
  memset(response, 0, SC_INQUIRY_LENGTH);
  return scsi_send_command(CDB_INQUIRY, 6, SCSI_FROM_DEVICE, response,
                           SC_INQUIRY_LENGTH, SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_poll_once(void) {
  uint8_t status[2];
  memset(status, 0, sizeof status);
  int32_t response = scsi_send_command(CDB_POLL, 6, SCSI_FROM_DEVICE, status,
                                       sizeof status, SC_COMMAND_TIMEOUT_MS);
  if(response < 0) return response;
#ifndef _WIN32
  /* SG_IO completes an underrun as a short read (scsiscan: -3); a
   * short status reply is no status, never "idle" (the zeroed buffer) */
  if(response != (int32_t)sizeof status) return SCSI_SHORT_REPLY;
#endif
  /* big-endian: the first byte is the high 8 bits */
  return (status[0] << 8) | status[1];
}

const char* sc_poll_name(uint32_t status) {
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

int32_t sc_window_exchange(uint8_t descriptor[SC_WINDOW_LENGTH]) {
  return scsi_send_command(CDB_WIN, 10, SCSI_TO_DEVICE, descriptor,
                           SC_WINDOW_LENGTH, SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_send_window(const uint8_t* template_descriptor) {
  uint8_t descriptor[SC_WINDOW_LENGTH];
  memcpy(descriptor, template_descriptor, sizeof descriptor);
  return sc_window_exchange(descriptor);
}

int32_t sc_read_page(const sc_page* page, uint8_t* buffer) {
  uint8_t cdb[10];
  memcpy(cdb, CDB_PAGE, sizeof cdb);
  cdb[2] = page->id;
  /* the 24-bit offset, high byte first: shift each byte down to the
   * bottom 8 bits */
  cdb[3] = (uint8_t)(page->offset >> 16);
  cdb[4] = (uint8_t)(page->offset >> 8);
  cdb[5] = (uint8_t)(page->offset & 0xff);
  /* the 16-bit length, high byte first */
  cdb[7] = (uint8_t)(page->length >> 8);
  cdb[8] = (uint8_t)(page->length & 0xff);
  memset(buffer, 0, page->length);
  return scsi_send_command(cdb, 10, SCSI_FROM_DEVICE, buffer, page->length,
                           SC_COMMAND_TIMEOUT_MS);
}

/* the Faul Pixs table: the same bytes as sc_standard_pages' "FaulPixs
 * table" */
static const sc_page faulty_pixels_page = {
  0xe0, 0x000400, SC_FAULTY_PIXELS_LENGTH, "FaulPixs table"};

int32_t sc_read_faulty_pixels(uint8_t buffer[SC_FAULTY_PIXELS_LENGTH]) {
  return sc_read_page(&faulty_pixels_page, buffer);
}

int32_t sc_read_block(uint8_t* buffer, uint16_t block_length) {
  uint8_t cdb[10];
  memcpy(cdb, CDB_GRAB, sizeof cdb);
  /* the 16-bit block length, high byte first */
  cdb[7] = (uint8_t)(block_length >> 8);
  cdb[8] = (uint8_t)(block_length & 0xff);
  return scsi_send_command(cdb, 10, SCSI_FROM_DEVICE, buffer, block_length,
                           SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_get_window(uint8_t descriptor[SC_WINDOW_LENGTH]) {
  /* GET WINDOW, the length (0x54 = SC_WINDOW_LENGTH) in CDB bytes 6-7
   * as SET WINDOW */
  static const uint8_t cdb[10] = {0x25, 0, 0, 0, 0, 0, 0, 0x54, 0, 0};
  memset(descriptor, 0, SC_WINDOW_LENGTH);
  return scsi_send_command(cdb, 10, SCSI_FROM_DEVICE, descriptor,
                           SC_WINDOW_LENGTH, SC_COMMAND_TIMEOUT_MS);
}

/* scsiscan rejects a NULL carrier (GLE 87): a dummy buffer, no data */
int32_t sc_scan_stop_no_data(void) {
  uint8_t dummy[2] = {0, 0};
  return scsi_send_command(CDB_SCANSTOP, 6, 0x00, dummy, 0,
                           SC_COMMAND_TIMEOUT_MS);
}

int32_t sc_scan_stop_data_in(void) {
  uint8_t dummy[2] = {0, 0};
  return scsi_send_command(CDB_SCANSTOP, 6, SCSI_FROM_DEVICE, dummy, 2,
                           SC_COMMAND_TIMEOUT_MS);
}
