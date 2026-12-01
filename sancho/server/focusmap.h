/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_FOCUSMAP_H
#define FTWEBD_FOCUSMAP_H

#include <stdint.h>

#include "sc_focusmap.h"

int32_t focusmap_init(sc_focusmap* focusmap, const char* path);

int32_t focusmap_flush(sc_focusmap* focusmap);

#endif
