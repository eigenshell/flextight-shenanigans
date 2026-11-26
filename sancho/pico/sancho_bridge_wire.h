/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * sancho_bridge_wire.h — the Sancho bridge's wire format: SCSI commands
 * from a host to a BlueSCSI v2 board (RP2350) that runs them as the
 * initiator, over the board's USB serial port (CDC ACM).
 *
 * The same file lives in two places and must stay byte-identical:
 *   sancho-pico-bridge/src/sancho_bridge_wire.h   (the firmware)
 *   flexcolor_decomp/ftio/bridge_wire.h           (ftio's bridge transport)
 *
 * Every frame is an 8-byte header and `length` payload bytes. All
 * integers are little-endian and sit at the byte offsets named here; no
 * struct is ever sent as-is.
 *
 *   header[0]  SB_MAGIC0
 *   header[1]  SB_REQUEST (host -> bridge) or SB_REPLY (bridge -> host)
 *   header[2]  op
 *   header[3]  tag: the host's number for the request, echoed in the reply
 *   header[4]  length, u32
 *
 * The bridge answers every request exactly once, in the order the
 * requests arrived, so a host may send several before reading (the
 * flood's queue does). It never sends anything unasked and never runs a
 * SCSI command of its own: what reaches the scanner is what the host
 * sent.
 */
#ifndef SANCHO_BRIDGE_WIRE_H
#define SANCHO_BRIDGE_WIRE_H

#define SB_MAGIC0 0x53  /* 'S' */
#define SB_REQUEST 0x42 /* 'B' */
#define SB_REPLY 0x62   /* 'b' */
#define SB_HEADER 8

#define SB_VERSION 1
/* largest data phase in either direction, in bytes */
#define SB_MAX_DATA 65536u

/* ---- ops ---------------------------------------------------------- */

/* HELLO. Request: empty. Reply: SB_HELLO_REPLY bytes. */
#define SB_OP_HELLO 0x01
#define SB_HELLO_VERSION 0  /* u16 */
#define SB_HELLO_OWN_ID 2   /* u8: the bridge's SCSI ID */
#define SB_HELLO_CAPS 3     /* u8: SB_CAP_* */
#define SB_HELLO_MAX_DATA 4 /* u32 */
#define SB_HELLO_TEXT 8     /* 32 bytes, NUL-padded: firmware name */
#define SB_HELLO_TEXT_LENGTH 32
#define SB_HELLO_REPLY 40

/* the board can assert RST */
#define SB_CAP_BUS_RESET 0x01
/* the board can assert ATN (IDENTIFY, messages) */
#define SB_CAP_ATN 0x02

/* EXEC: one SCSI command. Request: SB_EXEC_REQUEST bytes, then
 * data_length data-out bytes when dir is SB_DIR_OUT. Reply:
 * SB_EXEC_REPLY bytes, then `transferred` data-in bytes when dir is
 * SB_DIR_IN, except after SB_RESULT_PARITY (no data then). The header's
 * length always counts what follows. Data phases may end early: the
 * request's data_length is an upper bound, as an allocation length. */
#define SB_OP_EXEC 0x02
#define SB_EXEC_TARGET 0      /* u8, 0-7 */
#define SB_EXEC_FLAGS 1       /* u8: SB_FLAG_* */
#define SB_EXEC_DIR 2         /* u8: SB_DIR_* */
#define SB_EXEC_CDB_LENGTH 3  /* u8, 6-16 */
#define SB_EXEC_DATA_LENGTH 4 /* u32: buffer size, at most SB_MAX_DATA */
#define SB_EXEC_TIMEOUT_MS 8  /* u32; 0: 30000 */
#define SB_EXEC_CDB 12        /* 16 bytes, the unused tail zero */
#define SB_EXEC_REQUEST 28

#define SB_EXEC_RESULT 0       /* u8: SB_RESULT_* */
#define SB_EXEC_STATUS 1       /* u8: SCSI status, 0xff when none came */
#define SB_EXEC_SENSE_LENGTH 2 /* u8: valid bytes of sense */
#define SB_EXEC_LAST_MESSAGE 3 /* u8: last MESSAGE IN byte, 0xff none */
#define SB_EXEC_TRANSFERRED 4  /* u32: data bytes moved */
#define SB_EXEC_ELAPSED_US 8   /* u32: selection to bus free */
#define SB_EXEC_SENSE 12       /* 32 bytes: REQUEST SENSE data */
#define SB_EXEC_SENSE_MAX 32
#define SB_EXEC_REPLY 44

#define SB_DIR_NONE 0
#define SB_DIR_IN 1  /* target -> host */
#define SB_DIR_OUT 2 /* host -> target */

/* check parity on data-in */
#define SB_FLAG_PARITY 0x01
/* on CHECK CONDITION, send REQUEST SENSE (32 bytes) and return it */
#define SB_FLAG_AUTOSENSE 0x02

/* BUS_RESET. Request: empty. Reply: 1 byte, SB_RESULT_*. */
#define SB_OP_BUS_RESET 0x03

/* BOOTSEL. Request: empty. Reply: 1 byte, SB_RESULT_OK; then the board
 * reboots into the RP2350's USB bootloader (a UF2 drive). Opening the
 * serial port at 1200 baud does the same. */
#define SB_OP_BOOTSEL 0x04

/* LOG. Request: empty. Reply: the firmware's log text written since the
 * last LOG, at most SB_LOG_MAX bytes per reply. */
#define SB_OP_LOG 0x05
#define SB_LOG_MAX 4096u

/* ---- results ------------------------------------------------------ */

/* the command ran: SB_EXEC_STATUS holds the target's status */
#define SB_RESULT_OK 0
/* no target answered selection at that ID */
#define SB_RESULT_NO_SELECT 1
/* the command outlasted its timeout; the bus was released */
#define SB_RESULT_TIMEOUT 2
/* a data-in parity error; the data is not returned */
#define SB_RESULT_PARITY 3
/* the target asked for more data than the request carried or allowed
 * (zeros were sent / the excess was dropped); status and data are kept */
#define SB_RESULT_OVERRUN 4
/* the target broke the protocol (no status, a second COMMAND phase) */
#define SB_RESULT_PHASE 5
/* the request itself was malformed */
#define SB_RESULT_BAD_REQUEST 6
/* this board cannot do that (BUS_RESET without an RST driver) */
#define SB_RESULT_UNSUPPORTED 7

#endif
