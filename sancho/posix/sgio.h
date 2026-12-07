/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IO_SGIO_H
#define IO_SGIO_H

int io_sgio_dir(unsigned char srb_direction, unsigned payload_length_bytes);

#define IO_SGIO_TIMEOUT (-2)
#define IO_SGIO_ERROR (-3)

int io_sgio_result(int status, int host_status, int driver_status, int resid,
                   unsigned dxfer_length_bytes, unsigned* moved_bytes);

unsigned io_sgio_out_len(const unsigned char* cdb, int cdb_length,
                         unsigned host_data_length_bytes);

int io_sgio_pad_short_data_out_with_zeros(const unsigned char* data,
                                          unsigned data_length_bytes,
                                          unsigned cdb_count_bytes,
                                          unsigned char* padded,
                                          unsigned padded_capacity_bytes);

unsigned io_sgio_count_the_callers_bytes_as_windows_does(
  unsigned moved_bytes, unsigned caller_data_length_bytes);

const char* io_sgio_host_name(int host_status);

#endif
