/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_PAGE_H
#define SC_MICROCODE_PAGE_H

/* The microcode upload page Sancho serves on the station,
 * portal/microcode.html, gzipped (level 9, no name, no time), as C
 * bytes. Made at build time, never kept in git:
 *
 *   python3 portal/embed.py portal/microcode.html \
 *     portal/sc_microcode_page.c sc_microcode_page sc_microcode_page.h
 *
 * (make: sancho/Makefile; the Pico's CMake runs the same command). */

#include <stdint.h>

/* the gzipped page, sc_microcode_page_bytes long */
extern const uint8_t sc_microcode_page[];
extern const uint32_t sc_microcode_page_bytes;

#endif
