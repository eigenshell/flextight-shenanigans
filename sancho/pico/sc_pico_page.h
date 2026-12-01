/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_PAGE_H
#define SC_PICO_PAGE_H

#include <stdint.h>

typedef struct sc_pico_page_file {
  const char* name;
  const char* content_type;
  const char* quoted_etag;
  const uint8_t* gzipped_bytes;
  uint32_t gzipped_length;
} sc_pico_page_file;

extern const sc_pico_page_file sc_pico_page_files[];
extern const uint32_t sc_pico_page_file_count;
extern const uint32_t sc_pico_page_gzipped_bytes;

#endif
