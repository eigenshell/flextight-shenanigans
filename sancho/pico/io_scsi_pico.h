/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftio's SCSI seam (ftio/io_scsi.h) on the Pico: Sancho's own initiator
 * (sc_pico_scsi) underneath, so libsancho's sc_find_and_open_scanner and
 * sc_upload_microcode run unchanged on the RP2350. Only what those need
 * is here: the candidates, one command (io_send_command,
 * io_send_command_to), io_error_text, io_close_scanner, the clock and
 * the sleep, and the scan stream's read queue (one READ at a time, not
 * overlapped: Part G tunes it). No io_scsi_init, no bus reset (the
 * board has no RST driver): a caller of those does not link.
 *
 * Candidates are the SCSI IDs 0-6 (7 is ours), the one that last
 * answered selection first, so a probe of a scanner that is on usually
 * costs one INQUIRY. A candidate opens when a target answers selection
 * at its ID (one INQUIRY: an ID nobody answers costs the initiator's
 * 250 ms selection timeout); its handle is the ID. Parity is checked
 * on every byte from a target, unless that target's INQUIRY came back
 * good only without the check: then it stays off for that ID (said
 * once, through io_open_candidate's say).
 *
 * The clock and the sleep come from the bus ops given to
 * io_scsi_pico_start (the same ones sc_pico_scsi_init got): io_now_ms
 * counts their microsecond clock up into a 32-bit millisecond clock,
 * and io_sleep_ms calls their idle op (the firmware's USB, Wi-Fi and
 * watchdog) while it waits. The host test hands in its simulated bus.
 *
 * One core, one command at a time, like the initiator itself. */
#ifndef IO_SCSI_PICO_H
#define IO_SCSI_PICO_H

#include "sc_pico_scsi.h"

/* Once, after sc_pico_scsi_init(bus_ops): keeps bus_ops (it must stay
 * valid) for the clock and the sleep, forgets every target's parity and
 * the last answering ID, and closes the scanner (g_io_scanner). */
void io_scsi_pico_start(const sc_pico_scsi_bus_ops* bus_ops);

#endif
