/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_WIFI_H
#define SC_PICO_WIFI_H

#include <stdbool.h>

void sc_pico_wifi_setup(void);

void sc_pico_wifi_poll_network(void);

void sc_pico_wifi_poll_outside_commands(void);

bool sc_pico_wifi_is_on(void);

struct netif;

struct netif* sc_pico_wifi_addressed_station_or_null(void);

#endif
