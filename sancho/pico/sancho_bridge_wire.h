/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SANCHO_BRIDGE_WIRE_H
#define SANCHO_BRIDGE_WIRE_H

#define SB_U8_BYTES 1
#define SB_U16_BYTES 2
#define SB_U32_BYTES 4

#define SB_MAGIC0 'S'
#define SB_REQUEST 'B'
#define SB_REPLY 'b'

#define SB_HEADER_MAGIC 0
#define SB_HEADER_KIND 1
#define SB_HEADER_OP 2
#define SB_HEADER_TAG 3
#define SB_HEADER_LENGTH 4
#define SB_HEADER 8

#define SB_VERSION 1
#define SB_MAX_DATA 65536u

#define SB_OP_HELLO 0x01
#define SB_HELLO_VERSION 0
#define SB_HELLO_OWN_ID 2
#define SB_HELLO_CAPS 3
#define SB_HELLO_MAX_DATA 4
#define SB_HELLO_TEXT 8
#define SB_HELLO_TEXT_LENGTH 32
#define SB_HELLO_REPLY 40

#define SB_CAP_BUS_RESET 0x01
#define SB_CAP_ATN 0x02

#define SB_OP_EXEC 0x02
#define SB_EXEC_TARGET 0
#define SB_EXEC_FLAGS 1
#define SB_EXEC_DIR 2
#define SB_EXEC_CDB_LENGTH 3
#define SB_EXEC_DATA_LENGTH 4
#define SB_EXEC_TIMEOUT_MS 8
#define SB_EXEC_CDB 12
#define SB_EXEC_REQUEST 28

#define SB_EXEC_TARGET_MAX 7
#define SB_EXEC_CDB_LENGTH_MIN 6
#define SB_EXEC_CDB_LENGTH_MAX 16
#define SB_EXEC_TIMEOUT_MS_WHEN_0 30000u

#define SB_EXEC_RESULT 0
#define SB_EXEC_STATUS 1
#define SB_EXEC_SENSE_LENGTH 2
#define SB_EXEC_LAST_MESSAGE 3
#define SB_EXEC_TRANSFERRED 4
#define SB_EXEC_ELAPSED_US 8
#define SB_EXEC_SENSE 12
#define SB_EXEC_SENSE_MAX 32
#define SB_EXEC_REPLY 44

#define SB_EXEC_NONE_CAME 0xff

#define SB_DIR_NONE 0
#define SB_DIR_IN 1
#define SB_DIR_OUT 2

#define SB_FLAG_PARITY 0x01
#define SB_FLAG_AUTOSENSE 0x02

#define SB_OP_BUS_RESET 0x03
#define SB_OP_BOOTSEL 0x04
#define SB_RESULT_REPLY SB_U8_BYTES

#define SB_OP_LOG 0x05
#define SB_LOG_MAX 4096u

#define SB_RESULT_OK 0
#define SB_RESULT_NO_SELECT 1
#define SB_RESULT_TIMEOUT 2
#define SB_RESULT_PARITY 3
#define SB_RESULT_OVERRUN 4
#define SB_RESULT_PHASE 5
#define SB_RESULT_BAD_REQUEST 6
#define SB_RESULT_UNSUPPORTED 7

_Static_assert(SB_MAGIC0 == 0x53 && SB_REQUEST == 0x42 && SB_REPLY == 0x62,
               "header bytes");
_Static_assert(SB_HEADER_KIND == SB_HEADER_MAGIC + SB_U8_BYTES, "u8 magic");
_Static_assert(SB_HEADER_OP == SB_HEADER_KIND + SB_U8_BYTES, "u8 kind");
_Static_assert(SB_HEADER_TAG == SB_HEADER_OP + SB_U8_BYTES, "u8 op");
_Static_assert(SB_HEADER_LENGTH == SB_HEADER_TAG + SB_U8_BYTES, "u8 tag");
_Static_assert(SB_HEADER == SB_HEADER_LENGTH + SB_U32_BYTES, "u32 length");

_Static_assert(SB_HELLO_OWN_ID == SB_HELLO_VERSION + SB_U16_BYTES,
               "u16 version");
_Static_assert(SB_HELLO_CAPS == SB_HELLO_OWN_ID + SB_U8_BYTES, "u8 own id");
_Static_assert(SB_HELLO_MAX_DATA == SB_HELLO_CAPS + SB_U8_BYTES, "u8 caps");
_Static_assert(SB_HELLO_TEXT == SB_HELLO_MAX_DATA + SB_U32_BYTES,
               "u32 max data");
_Static_assert(SB_HELLO_REPLY == SB_HELLO_TEXT + SB_HELLO_TEXT_LENGTH,
               "the text ends the reply");

_Static_assert(SB_EXEC_FLAGS == SB_EXEC_TARGET + SB_U8_BYTES, "u8 target");
_Static_assert(SB_EXEC_DIR == SB_EXEC_FLAGS + SB_U8_BYTES, "u8 flags");
_Static_assert(SB_EXEC_CDB_LENGTH == SB_EXEC_DIR + SB_U8_BYTES, "u8 dir");
_Static_assert(SB_EXEC_DATA_LENGTH == SB_EXEC_CDB_LENGTH + SB_U8_BYTES,
               "u8 cdb length");
_Static_assert(SB_EXEC_TIMEOUT_MS == SB_EXEC_DATA_LENGTH + SB_U32_BYTES,
               "u32 data length");
_Static_assert(SB_EXEC_CDB == SB_EXEC_TIMEOUT_MS + SB_U32_BYTES, "u32 timeout");
_Static_assert(SB_EXEC_REQUEST == SB_EXEC_CDB + SB_EXEC_CDB_LENGTH_MAX,
               "the cdb ends the request");

_Static_assert(SB_EXEC_STATUS == SB_EXEC_RESULT + SB_U8_BYTES, "u8 result");
_Static_assert(SB_EXEC_SENSE_LENGTH == SB_EXEC_STATUS + SB_U8_BYTES,
               "u8 status");
_Static_assert(SB_EXEC_LAST_MESSAGE == SB_EXEC_SENSE_LENGTH + SB_U8_BYTES,
               "u8 sense length");
_Static_assert(SB_EXEC_TRANSFERRED == SB_EXEC_LAST_MESSAGE + SB_U8_BYTES,
               "u8 last message");
_Static_assert(SB_EXEC_ELAPSED_US == SB_EXEC_TRANSFERRED + SB_U32_BYTES,
               "u32 transferred");
_Static_assert(SB_EXEC_SENSE == SB_EXEC_ELAPSED_US + SB_U32_BYTES,
               "u32 elapsed");
_Static_assert(SB_EXEC_REPLY == SB_EXEC_SENSE + SB_EXEC_SENSE_MAX,
               "the sense ends the reply");

_Static_assert(SB_RESULT_UNSUPPORTED <= 0xff, "every result fits its u8");

#endif
