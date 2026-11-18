/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sgio.c: SG_IO directions and how completions map to ft's codes. The
 * literals are Linux's (scsi/sg.h; the midlayer's host bytes), pinned
 * here, not taken from sgio.c. */
#include <string.h>

#include "ftest.h"
#include "sgio.h"

int main(void) {
  unsigned got = 99;

  /* directions: in, out, none; no payload is always none (scanstop) */
  CHECK(io_sgio_dir(0x40, 2) == -3);  /* SG_DXFER_FROM_DEV */
  CHECK(io_sgio_dir(0x80, 84) == -2); /* SG_DXFER_TO_DEV */
  CHECK(io_sgio_dir(0x00, 0) == -1);  /* SG_DXFER_NONE */
  CHECK(io_sgio_dir(0x40, 0) == -1);
  CHECK(io_sgio_dir(0x80, 0) == -1);

  /* full read */
  CHECK(io_sgio_result(0, 0, 0, 0, 3996, &got) == 0 && got == 3996);
  /* empty read: an underrun of everything, normal while the host is
   * ahead of the CCD */
  got = 99;
  CHECK(io_sgio_result(0, 0, 0, 3996, 3996, &got) == 0 && got == 0);
  /* partial read */
  CHECK(io_sgio_result(0, 0, 0, 1000, 3996, &got) == 0 && got == 2996);
  /* a resid past the length or negative cannot make bytes up */
  CHECK(io_sgio_result(0, 0, 0, 5000, 3996, &got) == 0 && got == 0);
  CHECK(io_sgio_result(0, 0, 0, -4, 3996, &got) == 0 && got == 3996);
  /* no data phase */
  CHECK(io_sgio_result(0, 0, 0, 0, 0, &got) == 0 && got == 0);
  /* DRIVER_SENSE (0x08) with GOOD status: still a completion */
  CHECK(io_sgio_result(0, 0, 0x08, 0, 84, &got) == 0 && got == 84);

  /* timeouts: DID_TIME_OUT (3), DRIVER_TIMEOUT (6) */
  CHECK(io_sgio_result(0, 0x03, 0, 0, 2, &got) == IO_SGIO_TIMEOUT && got == 0);
  CHECK(io_sgio_result(0, 0, 0x06, 0, 2, &got) == IO_SGIO_TIMEOUT);

  /* right after the microcode trailer: DID_NO_CONNECT (1), zeroed
   * sense, for ~3 s (stage 1 of the upload) */
  got = 99;
  CHECK(io_sgio_result(0, 0x01, 0, 0, 2, &got) == IO_SGIO_ERROR && got == 0);
  CHECK(strcmp(io_sgio_host_name(0x01), "DID_NO_CONNECT") == 0);
  /* CHECK CONDITION (status 0x02) with sense */
  CHECK(io_sgio_result(0x02, 0, 0x08, 0, 2, &got) == IO_SGIO_ERROR);
  /* BUSY (0x08), DID_BUS_BUSY (2), DRIVER_ERROR (4) */
  CHECK(io_sgio_result(0x08, 0, 0, 0, 2, &got) == IO_SGIO_ERROR);
  CHECK(io_sgio_result(0, 0x02, 0, 0, 2, &got) == IO_SGIO_ERROR);
  CHECK(io_sgio_result(0, 0, 0x04, 0, 2, &got) == IO_SGIO_ERROR);
  CHECK(strcmp(io_sgio_host_name(0x42), "") == 0);

  /* data-out lengths the microcode asks for (3000:247d: CDB bytes 6-8,
   * BE 24-bit), on FlexColor's captured CDBs */
  {
    /* SetWindow, every session: 84-byte descriptor, 0x005400 asked */
    static const unsigned char win[10] = {0x24, 0, 0, 0, 0, 0, 0, 0x54, 0, 0};
    /* microcode chunk: 10-byte header + 4096 code = 4106; the trailer: 10 */
    static const unsigned char chunk[10] = {0x3b, 0x01, 0,    0,    0,
                                            0,    0,    0x10, 0x0a, 0};
    static const unsigned char trailer[10] = {0x3b, 0x01, 0,    0,    0,
                                              0,    0,    0x00, 0x0a, 0};
    /* ScannerReady, INQUIRY: data-in, never padded */
    static const unsigned char poll[6] = {0xdf, 0, 0, 0, 0x02, 0};
    CHECK(io_sgio_out_len(win, 10, 84) == 21504);
    CHECK(io_sgio_out_len(chunk, 10, 4106) == 4106);
    CHECK(io_sgio_out_len(trailer, 10, 10) == 10);
    CHECK(io_sgio_out_len(poll, 6, 2) == 2);
  }
  return TEST_DONE();
}
