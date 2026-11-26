/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_SCSI_H
#define SC_PICO_SCSI_H

#include <stdbool.h>
#include <stdint.h>

/* Sancho's own SCSI-2 initiator, written from the standard (no BlueSCSI
 * code). It runs one command from selection to bus free as the only
 * initiator on the bus (ID 7): selection without arbitration, no ATN (so
 * no IDENTIFY, LUN 0, the target never disconnects) and no RST.
 *
 * The protocol (sc_pico_scsi.c) sees the bus only through
 * sc_pico_scsi_bus_ops, so the host test runs it unchanged against a
 * simulated target. sc_pico_scsi_bus.c holds the RP2350 ops for the
 * BlueSCSI v2 Desktop 50-pin board.
 *
 * Outcomes and result fields mean what the bridge wire's EXEC reply says
 * (sancho_bridge_wire.h); the outcome numbers are SB_RESULT_*'s.
 *
 * One command at a time, from one core: the initiator keeps its bus in a
 * static and is not reentrant. */

/* our own SCSI ID: the data bus line asserted next to the target's
 * during selection */
#define SC_PICO_SCSI_OWN_ID 7
/* longest CDB, in bytes */
#define SC_PICO_SCSI_CDB_MAX 16
/* REQUEST SENSE allocation length of the autosense, in bytes */
#define SC_PICO_SCSI_SENSE_MAX 32
/* a command's timeout_ms of 0 means this */
#define SC_PICO_SCSI_DEFAULT_TIMEOUT_MS 30000u
/* longest timeout a command may ask for (the microsecond clock wraps
 * after 71 minutes) */
#define SC_PICO_SCSI_MAX_TIMEOUT_MS 3600000u
/* status or last_message when the target sent none */
#define SC_PICO_SCSI_NO_BYTE 0xff

/* ---- the bus, as the protocol sees it -------------------------------- */

/* One bit per bus line. 1 = asserted, which is the low voltage on the
 * cable: the ops do the inverting. DB0-DB7 sit in bits 0-7, so a data
 * byte is (lines & SC_PICO_SCSI_LINE_DATA). The other bit numbers are the
 * Desktop board's GPIO numbers for that line in initiator mode, so its
 * read_lines is one inversion and a mask (the byte loop reads the bus
 * several times per byte); ATN and RST, which it cannot read, take two
 * free bits. Any other bus maps its own lines onto these bits. */
#define SC_PICO_SCSI_LINE_DATA 0x000000ffu
#define SC_PICO_SCSI_LINE_PARITY (1u << 8)
#define SC_PICO_SCSI_LINE_CD (1u << 18)
#define SC_PICO_SCSI_LINE_REQ (1u << 19)
#define SC_PICO_SCSI_LINE_BSY (1u << 20)
#define SC_PICO_SCSI_LINE_SEL (1u << 21)
#define SC_PICO_SCSI_LINE_IO (1u << 22)
#define SC_PICO_SCSI_LINE_ACK (1u << 26)
#define SC_PICO_SCSI_LINE_MSG (1u << 28)
#define SC_PICO_SCSI_LINE_ATN (1u << 29)
#define SC_PICO_SCSI_LINE_RST (1u << 30)

/* What a board (or the host test's simulated bus) does for the protocol.
 * Every op gets `context` back unchanged. */
typedef struct sc_pico_scsi_bus_ops {
  /* the backend's own state, passed to every op (NULL on the RP2350) */
  void* context;
  /* One snapshot of every line the board can read: SC_PICO_SCSI_LINE_*
   * bits set for the asserted lines. Lines the board cannot read read as
   * released (on the Desktop board in initiator mode: SEL, ACK, ATN,
   * RST). While the board drives the data bus, the data bits read back
   * what it drives. */
  uint32_t (*read_lines)(void* context);
  /* Drives DB0-DB7 and DBP: the SC_PICO_SCSI_LINE_DATA and
   * SC_PICO_SCSI_LINE_PARITY bits of data_lines are asserted, the other
   * data lines are driven released. The protocol computes the parity. */
  void (*drive_data)(void* context, uint32_t data_lines);
  /* Stops driving the data bus (the target may drive it then). */
  void (*release_data)(void* context);
  /* Asserts exactly the SC_PICO_SCSI_LINE_SEL / _ACK bits of
   * control_lines and releases the other one; 0 releases both. */
  void (*drive_control)(void* context, uint32_t control_lines);
  /* A free-running microsecond clock. It wraps; the protocol only ever
   * subtracts two readings. */
  uint32_t (*now_us)(void* context);
  /* Waits at least delay_ns nanoseconds (busy; at most 1 ms is asked). */
  void (*delay_ns)(void* context, uint32_t delay_ns);
  /* Called about once a millisecond while the initiator waits for the
   * target (for the firmware's USB / Wi-Fi polling). It must not touch
   * the bus or start a command. NULL: nothing is called. */
  void (*idle)(void* context);
} sc_pico_scsi_bus_ops;

/* ---- one command ----------------------------------------------------- */

/* The data phase the command expects; the numbers are SB_DIR_*'s. */
typedef enum {
  /* no data phase */
  SC_PICO_SCSI_DATA_NONE = 0,
  /* target to us (DATA IN) */
  SC_PICO_SCSI_DATA_IN = 1,
  /* us to target (DATA OUT) */
  SC_PICO_SCSI_DATA_OUT = 2
} sc_pico_scsi_direction;

/* How a command ended; the numbers are SB_RESULT_*'s. */
typedef enum {
  /* the command ran to COMMAND COMPLETE and bus free: status is the
   * target's (GOOD, CHECK CONDITION, BUSY, ...) */
  SC_PICO_SCSI_OK = 0,
  /* no target answered selection at that ID within 250 ms */
  SC_PICO_SCSI_NO_SELECT = 1,
  /* the command outlasted its timeout (or the bus never became free for
   * it); the bus was released and dummy bytes were clocked until the
   * target let go of BSY, for at most 10 s (sc_pico_scsi_is_bus_idle
   * tells whether it did) */
  SC_PICO_SCSI_TIMEOUT = 2,
  /* a data-in, status or message byte had bad parity (only when
   * check_parity); the data must not be trusted, status is kept */
  SC_PICO_SCSI_PARITY = 3,
  /* the target asked for more data than data_length or in the other
   * direction: zeros were sent / the excess was dropped; status and the
   * data within data_length are kept */
  SC_PICO_SCSI_OVERRUN = 4,
  /* the target broke the protocol: bus free without status or without
   * COMMAND COMPLETE (DISCONNECT included), more COMMAND bytes than
   * cdb_length, a second STATUS, MESSAGE OUT (we never assert ATN) or a
   * reserved phase. Every such byte was still handshaken (zeros out,
   * NO OPERATION for MESSAGE OUT), so the bus reached bus free. */
  SC_PICO_SCSI_PHASE = 5,
  /* the command itself is malformed (target_id, cdb_length, direction, a
   * NULL buffer, timeout_ms) or sc_pico_scsi_init was never called;
   * nothing touched the bus */
  SC_PICO_SCSI_BAD_REQUEST = 6
} sc_pico_scsi_outcome;

/* One SCSI command, as the bridge wire's EXEC request carries it. */
typedef struct sc_pico_scsi_command {
  /* the target's SCSI ID, 0-6 */
  uint8_t target_id;
  /* bytes of cdb sent, 1-SC_PICO_SCSI_CDB_MAX (the target decides how
   * many it takes from the operation code) */
  uint8_t cdb_length;
  /* the command descriptor block */
  uint8_t cdb[SC_PICO_SCSI_CDB_MAX];
  /* which data phase the command expects */
  sc_pico_scsi_direction direction;
  /* SC_PICO_SCSI_DATA_IN: receives up to data_length bytes */
  uint8_t* data_in;
  /* SC_PICO_SCSI_DATA_OUT: up to data_length bytes to send */
  const uint8_t* data_out;
  /* size of the direction's buffer: an upper bound, like an allocation
   * length. The target may end the data phase early (a short count with
   * good status, never an error). Ignored with SC_PICO_SCSI_DATA_NONE. */
  uint32_t data_length;
  /* check odd parity on every data-in, status and message byte (parity
   * is always generated on bytes we send) */
  bool check_parity;
  /* on CHECK CONDITION send REQUEST SENSE (SC_PICO_SCSI_SENSE_MAX bytes)
   * at once, as an HBA's autosense does, and return its data */
  bool autosense;
  /* selection to bus free, in milliseconds; 0: the default (30 s), at
   * most SC_PICO_SCSI_MAX_TIMEOUT_MS */
  uint32_t timeout_ms;
} sc_pico_scsi_command;

/* What came back; maps 1:1 onto the bridge wire's EXEC reply. */
typedef struct sc_pico_scsi_result {
  /* how the command ended (SB_RESULT_* numbers) */
  sc_pico_scsi_outcome outcome;
  /* the SCSI status byte; SC_PICO_SCSI_NO_BYTE when none came */
  uint8_t status;
  /* the last MESSAGE IN byte (normally 0x00 COMMAND COMPLETE);
   * SC_PICO_SCSI_NO_BYTE when none came */
  uint8_t last_message;
  /* valid bytes in sense: 0 unless autosense ran on CHECK CONDITION and
   * REQUEST SENSE ended OK with GOOD status */
  uint8_t sense_length;
  /* the autosense's REQUEST SENSE data */
  uint8_t sense[SC_PICO_SCSI_SENSE_MAX];
  /* data bytes moved between the bus and the caller's buffer (zeros
   * padded or excess dropped on OVERRUN are not counted) */
  uint32_t transferred;
  /* microseconds from the start of selection to bus free of the command
   * itself (the autosense is not counted) */
  uint32_t elapsed_us;
} sc_pico_scsi_result;

/* Takes the bus: keeps bus_ops (it must stay valid) and releases every
 * line we drive. Call once before sc_pico_scsi_run. */
void sc_pico_scsi_init(const sc_pico_scsi_bus_ops* bus_ops);

/* Is the bus free: BSY (and SEL, where the board can read it) released
 * for a bus settle delay? false before sc_pico_scsi_init. */
bool sc_pico_scsi_is_bus_idle(void);

/* Runs one command from selection to bus free (then the autosense, when
 * asked and the status is CHECK CONDITION). Waits for bus free first,
 * within the command's timeout. Never hangs: every wait has a deadline.
 * Returns the result; outcome says how it ended (see
 * sc_pico_scsi_outcome). */
sc_pico_scsi_result sc_pico_scsi_run(const sc_pico_scsi_command* command);

/* ---- the RP2350 board (sc_pico_scsi_bus.c, firmware build only) ------ */

/* Sets the BlueSCSI v2 Desktop 50-pin board's pins up for initiator mode
 * with every line released (J10 at Initiator, J11 ACK_En on) and returns
 * its ops for sc_pico_scsi_init.
 * idle  called while the initiator waits for the target (see
 *       sc_pico_scsi_bus_ops.idle; it gets NULL as context); NULL: none */
const sc_pico_scsi_bus_ops* sc_pico_scsi_bus_open(void (*idle)(void* context));

#endif
