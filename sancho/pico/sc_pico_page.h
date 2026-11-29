/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The page inside the server firmware (the Pico port, Part F): every
 * file of quixote/www gzipped at build time (embed_page.py), served
 * with Content-Encoding: gzip and revalidated by its ETag. */
#ifndef SC_PICO_PAGE_H
#define SC_PICO_PAGE_H

#include <stdint.h>

typedef struct sc_pico_page_file {
  const char* name;
  const char* type;
  /* the quoted ETag */
  const char* etag;
  /* gzipped */
  const uint8_t* bytes;
  uint32_t length;
} sc_pico_page_file;

extern const sc_pico_page_file sc_pico_page_files[];
extern const uint32_t sc_pico_page_file_count;
/* every file's gzipped bytes */
extern const uint32_t sc_pico_page_bytes;

#endif
