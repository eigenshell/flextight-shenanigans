/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sgio.h"

#define SG_DXFER_NONE (-1)
#define SG_DXFER_TO_DEV (-2)
#define SG_DXFER_FROM_DEV (-3)

#define DID_OK 0x00
#define DID_NO_CONNECT 0x01
#define DID_BUS_BUSY 0x02
#define DID_TIME_OUT 0x03
#define DID_BAD_TARGET 0x04
#define DID_ABORT 0x05
#define DID_PARITY 0x06
#define DID_ERROR 0x07
#define DID_RESET 0x08

#define DRIVER_CODE_MASK 0x0f
#define DRIVER_TIMEOUT 0x06
#define DRIVER_SENSE 0x08

#define SRB_FROM_DEVICE 0x40
#define SRB_TO_DEVICE 0x80

#define SET_WINDOW_OPCODE 0x24
#define WRITE_BUFFER_OPCODE 0x3b
#define TEN_BYTE_CDB 10

int io_sgio_dir(unsigned char srb_direction, unsigned payload_length_bytes) {
  if(payload_length_bytes == 0) return SG_DXFER_NONE;
  if(srb_direction == SRB_FROM_DEVICE) return SG_DXFER_FROM_DEV;
  if(srb_direction == SRB_TO_DEVICE) return SG_DXFER_TO_DEV;
  return SG_DXFER_NONE;
}

int io_sgio_result(int status, int host_status, int driver_status, int resid,
                   unsigned dxfer_length_bytes, unsigned* moved_bytes) {
  *moved_bytes = 0;
  if(host_status == DID_TIME_OUT ||
     (driver_status & DRIVER_CODE_MASK) == DRIVER_TIMEOUT)
    return IO_SGIO_TIMEOUT;
  if((status & 0xff) != 0 ||
     host_status != DID_OK ||
     (driver_status & ~DRIVER_SENSE))
    return IO_SGIO_ERROR;
  if(resid < 0) resid = 0;
  *moved_bytes = (unsigned)resid >= dxfer_length_bytes
                   ? 0
                   : dxfer_length_bytes - (unsigned)resid;
  return 0;
}

static unsigned microcode_data_out_dma_count_in_cdb_bytes_6_to_8(
  const unsigned char* cdb) {
  return ((unsigned)cdb[6] << 16) | ((unsigned)cdb[7] << 8) | cdb[8];
}

unsigned io_sgio_out_len(const unsigned char* cdb, int cdb_length,
                         unsigned host_data_length_bytes) {
  if(cdb_length != TEN_BYTE_CDB ||
     (cdb[0] != SET_WINDOW_OPCODE && cdb[0] != WRITE_BUFFER_OPCODE))
    return host_data_length_bytes;
  return microcode_data_out_dma_count_in_cdb_bytes_6_to_8(cdb);
}

int io_sgio_pad_short_data_out_with_zeros(const unsigned char* data,
                                          unsigned data_length_bytes,
                                          unsigned cdb_count_bytes,
                                          unsigned char* padded,
                                          unsigned padded_capacity_bytes) {
  unsigned index;
  if(cdb_count_bytes > padded_capacity_bytes ||
     data_length_bytes > cdb_count_bytes)
    return -1;
  for(index = 0; index < data_length_bytes; index++)
    padded[index] = data[index];
  for(; index < cdb_count_bytes; index++) padded[index] = 0;
  return 0;
}

unsigned io_sgio_count_the_callers_bytes_as_windows_does(
  unsigned moved_bytes, unsigned caller_data_length_bytes) {
  if(moved_bytes > caller_data_length_bytes) return caller_data_length_bytes;
  return moved_bytes;
}

const char* io_sgio_host_name(int host_status) {
  switch(host_status) {
    case DID_OK:
      return "DID_OK";
    case DID_NO_CONNECT:
      return "DID_NO_CONNECT";
    case DID_BUS_BUSY:
      return "DID_BUS_BUSY";
    case DID_TIME_OUT:
      return "DID_TIME_OUT";
    case DID_BAD_TARGET:
      return "DID_BAD_TARGET";
    case DID_ABORT:
      return "DID_ABORT";
    case DID_PARITY:
      return "DID_PARITY";
    case DID_ERROR:
      return "DID_ERROR";
    case DID_RESET:
      return "DID_RESET";
    default:
      return "";
  }
}
