/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_CONTROL_H
#define FTWEBD_CONTROL_H

#include <stdint.h>

uint32_t control_now_ms(void);

uint32_t control_clock(void* unused_context);

#endif
