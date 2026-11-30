/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PORTAL_H
#define SC_PORTAL_H

/* The setup portal's page, portal/setup.html, gzipped (level 9, no
 * name, no time), as C bytes. Made at build time, never kept in git:
 *
 *   python3 portal/embed.py portal/setup.html portal/sc_portal_page.c
 *
 * (make: sancho/Makefile; the Pico's CMake runs the same command). */

#include <stdint.h>

/* the gzipped page, sc_portal_page_bytes long */
extern const uint8_t sc_portal_page[];
extern const uint32_t sc_portal_page_bytes;

#endif
