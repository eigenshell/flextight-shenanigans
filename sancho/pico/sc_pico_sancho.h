/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_SANCHO_H
#define SC_PICO_SANCHO_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_server.h"

void sc_pico_sancho_setup(void);

bool sc_pico_sancho_poll_is_busy(void);

const sc_server* sc_pico_sancho_https_server(void);

#endif
