/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * io_host.h — ftio's host utilities: what a program on a PC needs from
 * the OS around the scanner, and a bare-metal Sancho does not. Device
 * paths (--device), Ctrl+C, the executable's path, files and free disk
 * space.
 *
 *   io_host_win.c    Windows (build.bat)
 *   io_host_posix.c  Linux (Makefile)
 *   test/ftio_fake.c the tests' stand-in (ft_fake)
 *
 * The device paths live with the transport that opens them
 * (io_scsi_win.c, io_scsi_posix.c). Nothing here prints or exits.
 */
#ifndef IO_HOST_H
#define IO_HOST_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define IO_PATH_MAX MAX_PATH
#define IO_SCANNER_DEVICE_NAME "\\\\.\\ScannerN"
#else
#define IO_PATH_MAX 4096
#define IO_SCANNER_DEVICE_NAME "/dev/sgN"
#endif

/* Once, before anything else. */
void io_host_init(void);

/* --device PATH: probe only this device (NULL: every candidate). */
void io_set_device_path(const char* path);

/* The i-th device to probe (i = 0, 1, ...) into path: 1, or 0 past the
 * last. */
int32_t io_candidate_path(int32_t i, char* path, size_t cap);

/* Ctrl+C (and SIGTERM on POSIX): set *flag instead of ending the
 * process. 0, or -1 when it cannot be caught. */
int32_t io_catch_ctrl_c(volatile int* flag);

/* This executable's path into exe ("" if unknown). */
void io_own_exe_path(char exe[IO_PATH_MAX + 1]);
/* Atomically replace path by tmp: 0, or -1 (io_os_error_text says
 * why). */
int32_t io_replace_file(const char* tmp, const char* path);
/* Free bytes for the caller in dir (NULL: the current directory): 0, or
 * -1 (io_os_error_text says why). */
int32_t io_disk_free_bytes(const char* dir, double* bytes);
/* The last OS error, as ft prints it ("GLE=5" / "errno 13: ..."). */
const char* io_os_error_text(void);

#endif
