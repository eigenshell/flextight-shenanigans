/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * io_host_win.c — ftio's host utilities on Windows (io_host.h). The
 * device paths are in io_scsi_win.c, with the probe that uses them.
 */
#include <stdint.h>
#include <stdio.h>

#include "io_host.h"

void io_host_init(void) {}

static volatile int* g_flag;

static BOOL WINAPI on_ctrl(DWORD type) {
  if(type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
    *g_flag = 1;
    return TRUE;
  }
  return FALSE;
}

int32_t io_catch_ctrl_c(volatile int* flag) {
  g_flag = flag;
  SetConsoleCtrlHandler(on_ctrl, TRUE);
  return 0;
}

void io_own_exe_path(char exe[IO_PATH_MAX + 1]) {
  DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
  exe[n > 0 && n < MAX_PATH ? n : 0] = 0;
}

int32_t io_replace_file(const char* tmp, const char* path) {
  return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}

int32_t io_disk_free_bytes(const char* dir, double* bytes) {
  ULARGE_INTEGER avail;
  if(!GetDiskFreeSpaceExA(dir, &avail, NULL, NULL)) return -1;
  *bytes = (double)avail.QuadPart;
  return 0;
}

const char* io_os_error_text(void) {
  static char buf[32];
  sprintf(buf, "GLE=%lu", GetLastError());
  return buf;
}
