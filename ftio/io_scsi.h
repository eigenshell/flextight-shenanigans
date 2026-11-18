/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * io_scsi.h — ftio's SCSI seam: what Sancho needs from below to talk to
 * the scanner, so what a bare-metal port (the RP2350) implements. Find
 * and open the scanner, send one command, the flood's read queue, the
 * bus reset, and the clock that Sancho's waits and timeouts run on.
 *
 *   io_scsi_win.c    Windows: the scsiscan.sys 44-byte SRB + ioctl
 *                    0x190012 that FlexColor uses, overlapped (build.bat)
 *   io_scsi_posix.c  Linux: SG_IO on /dev/sgN (Makefile)
 *   test/ftio_fake.c a scripted scanner for the tests (ft_fake)
 *
 * Everything that decides WHAT goes on the wire (CDBs, descriptors, the
 * loader-vs-microcode choice, the flood's line counting) stays above, in
 * Sancho (sancho/) and ft (ft/); this layer only moves the bytes and
 * reports how it went. It never prints and never exits: a failure comes
 * back as a code, and where there is more to say, the words go to the
 * caller's io_text_function. The host's own calls are in io_host.h.
 */
#ifndef IO_SCSI_H
#define IO_SCSI_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef HANDLE io_scanner_handle;
#define IO_NO_SCANNER INVALID_HANDLE_VALUE
#else
typedef int io_scanner_handle;
#define IO_NO_SCANNER (-1)
#endif

/* host -> device */
#define IO_TO_DEVICE 0x80
/* device -> host */
#define IO_FROM_DEVICE 0x40

/* How a command failed (io_send_command); io_error_text says more. */
typedef enum io_result {
  /* the OS refused it (Linux: SG_IO, Windows: DeviceIoControl) */
  IO_REJECTED = -1,
  /* no answer in time */
  IO_TIMED_OUT = -2,
  /* it completed with an error (CHECK CONDITION, a host or driver
   * failure) */
  IO_COMPLETED_WITH_ERROR = -3,
  /* the callers' own: a reply shorter than it must be (POSIX only) */
  IO_SHORT_REPLY = -4
} io_result;

/* Takes what ftio has to say about a failure: one or more whole lines,
 * each ending in a newline. context is the caller's, passed on as it
 * came. The caller decides where it goes (ft prints it). */
typedef void io_text_function(void* context, const char* text);

/* The open scanner (IO_NO_SCANNER: none). */
extern io_scanner_handle g_io_scanner;

/* Once, before any command: 0, or -1 (what failed went to say). */
int32_t io_scsi_init(io_text_function* say, void* context);

/* How many candidates to probe: one with a --device path (io_host.h),
 * otherwise every one the transport knows. */
uint32_t io_candidate_count(void);

/* Opens candidate number index for the commands below. IO_NO_SCANNER
 * when it is absent, not the scanner's kind, or busy; a busy or
 * forbidden one, or one that is not what it should be, is told to say
 * (POSIX). */
io_scanner_handle io_open_candidate(uint32_t index, io_text_function* say,
                                    void* context);
void io_close_scanner(io_scanner_handle device);

/* One command to g_io_scanner; dir IO_FROM_DEVICE / IO_TO_DEVICE, or 0
 * with data_length 0 (no data phase). Returns the bytes transferred, or
 * an io_result. */
int32_t io_send_command(const uint8_t* cdb, int32_t cdb_length, uint8_t dir,
                        uint8_t* data, uint32_t data_length,
                        uint32_t timeout_ms);
/* Same as io_send_command, but to device instead of g_io_scanner (used
 * while probing candidates, before one is known to be the scanner). */
int32_t io_send_command_to(io_scanner_handle device, const uint8_t* cdb,
                           int32_t cdb_length, uint8_t dir, uint8_t* data,
                           uint32_t data_length, uint32_t timeout_ms);
/* What a negative io_send_command code means, as ft prints it (the
 * last failure's details: errno, status, sense). */
const char* io_error_text(int32_t code);

/* The flood's queue: depth ReadExt-style data-in commands (cdb,
 * block_length bytes each) in flight at once, issued and reaped in
 * order by slot (seq % depth). Each slot owns its buffer. */
typedef struct io_read_queue io_read_queue;
typedef enum io_read_result {
  /* a whole block */
  IO_READ_FULL = 0,
  /* an underrun (normal: the host is ahead of the CCD) */
  IO_READ_SHORT = 1,
  IO_READ_TIMEOUT = -2,
  IO_READ_ERROR = -3
} io_read_result;
/* NULL when it cannot open (why, if anything says, went to say). Every
 * later failure of the queue is told to the same say and context, as
 * lines that start with a newline ("\nflood read <seq>: ..."). */
io_read_queue* io_read_queue_open(int32_t depth, const uint8_t cdb[10],
                                  uint16_t block_length, uint32_t timeout_ms,
                                  io_text_function* say, void* context);
uint8_t* io_read_queue_buffer(io_read_queue* queue, int32_t slot);
/* 0 queued, -1 refused ("flood issue <seq>: ..." went to say) */
int32_t io_read_queue_issue(io_read_queue* queue, int32_t slot, long seq);
/* Waits up to timeout_ms for the slot's command. IO_READ_SHORT: *got
 * bytes, maybe 0, never line data (Linux's empty read has 10).
 * IO_READ_TIMEOUT and IO_READ_ERROR may have told say why. */
io_read_result io_read_queue_wait(io_read_queue* queue, int32_t slot, long seq,
                                  uint32_t timeout_ms, uint32_t* got);
/* Frees the queue; cancel: first cancel or drain what is still in
 * flight */
void io_read_queue_close(io_read_queue* queue, int32_t cancel);

/* busreset: SCSI bus reset of the bus that hosts g_io_scanner (refused
 * when anything else is on it). Every step and the outcome go to say.
 * 0 issued, -1 not. */
int32_t io_bus_reset(io_text_function* say, void* context);

/* Monotonic milliseconds (wraps at 2^32) and a sleep: the clock of
 * every wait and timeout above the transport. */
uint32_t io_now_ms(void);
void io_sleep_ms(uint32_t ms);

#endif
