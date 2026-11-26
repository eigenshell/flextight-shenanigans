/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * io_host.h — ftio's host utilities: what a program on a PC needs from
 * the OS around the scanner, and a bare-metal Sancho does not. Device
 * paths (--device), Ctrl+C and the executable's path.
 *
 *   io_host_posix.c  Linux (Makefile)
 *   test/ftio_fake.c the tests' stand-in (ft_fake)
 *
 * The device paths live with the transport that opens them
 * (io_scsi_posix.c). Nothing here prints or exits.
 */
#ifndef IO_HOST_H
#define IO_HOST_H

#include <stddef.h>
#include <stdint.h>

#define IO_PATH_MAX 4096
#define IO_SCANNER_DEVICE_NAME "/dev/sgN"

/* Once, before anything else. */
void io_host_init(void);

/* --device PATH: probe only this device (NULL: every candidate). */
void io_set_device_path(const char* path);

/* The i-th device to probe (i = 0, 1, ...) into path: 1, or 0 past the
 * last. */
int32_t io_candidate_path(int32_t i, char* path, size_t cap);

/* Ctrl+C and SIGTERM: set *flag instead of ending the
 * process. 0, or -1 when it cannot be caught. */
int32_t io_catch_ctrl_c(volatile int* flag);

/* This executable's path into exe ("" if unknown). */
void io_own_exe_path(char exe[IO_PATH_MAX + 1]);

#endif
